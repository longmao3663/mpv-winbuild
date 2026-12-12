"""Fetch an isolated MSYS2 UCRT64 development SDK; never installs system files."""
import argparse
import concurrent.futures
import hashlib
import io
import json
from pathlib import Path
import re
import tarfile
import tempfile
import urllib.request
import time

BASE = 'https://repo.msys2.org/mingw/ucrt64/'
PREFIX = 'mingw-w64-ucrt-x86_64-'

def fetch(url):
    for attempt in range(3):
        try:
            with urllib.request.urlopen(url, timeout=50) as response:
                return response.read()
        except (TimeoutError, OSError):
            if attempt == 2:
                raise
            time.sleep(2 ** attempt)

def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('directory', type=Path)
    parser.add_argument('--download', action='store_true')
    parser.add_argument('--locked', action='store_true', help='read the existing package manifest')
    args = parser.parse_args()
    args.directory.mkdir(parents=True, exist_ok=True)
    if args.locked:
        summary = json.loads((args.directory / 'packages.json').read_text())
    else:
        summary = resolve()
        (args.directory / 'packages.json').write_text(json.dumps(summary, indent=2))
    print(json.dumps({'packages': len(summary), 'bytes': sum(p['bytes'] for p in summary)}), flush=True)
    if args.download:
        install(args.directory, summary)


def resolve():
    database = fetch(BASE + 'ucrt64.db')
    packages = {}
    with tarfile.open(fileobj=io.BytesIO(database)) as archive:
        for member in archive:
            if not member.name.endswith('/desc'):
                continue
            chunks = archive.extractfile(member).read().decode().strip().split('\n\n')
            fields = {c.splitlines()[0].strip('%'): c.splitlines()[1:] for c in chunks}
            packages[fields['NAME'][0]] = fields
    selected = {}
    providers = {}
    for package_name, fields in packages.items():
        for provided in fields.get('PROVIDES', []):
            providers[re.split('[<>=]', provided)[0]] = package_name
    def visit(name):
        name = re.split('[<>=]', name)[0]
        if name not in packages:
            name = providers[name]
        if name in selected:
            return
        p = packages[name]
        selected[name] = p
        for dep in p.get('DEPENDS', []):
            visit(dep)
    for name in ('ffmpeg', 'libplacebo', 'libass', 'pkgconf'):
        visit(PREFIX + name)
    summary = [{'name': name, 'version': p['VERSION'][0], 'file': p['FILENAME'][0],
                'sha256': p['SHA256SUM'][0], 'bytes': int(p['CSIZE'][0])}
               for name, p in selected.items()]
    return summary


def sdk_member(member):
    path = member.name
    if path.startswith('ucrt64/bin/'):
        return path.lower().endswith('.dll') or path.rsplit('/', 1)[1] in {
            'pkgconf.exe', 'spirv-val.exe', 'spirv-dis.exe'}
    if path.startswith('ucrt64/lib/'):
        return (path.endswith('.dll.a') or path.startswith('ucrt64/lib/pkgconfig/')
                or (path.endswith('.a') and path.startswith(('ucrt64/lib/libspirv-', 'ucrt64/lib/libshaderc'))))
    return path.startswith('ucrt64/include/')


def install(directory, summary, cache=None):
    cache = cache or directory / 'packages'
    cache.mkdir(exist_ok=True)
    def download(p):
        dest = cache / p['file']
        data = dest.read_bytes() if dest.exists() else fetch(BASE + p['file'])
        if hashlib.sha256(data).hexdigest() != p['sha256']:
            raise ValueError('Package digest mismatch: ' + p['name'])
        if not dest.exists():
            with tempfile.NamedTemporaryFile(dir=cache, delete=False) as tmp:
                tmp.write(data)
            Path(tmp.name).replace(dest)
            print('Downloaded ' + p['file'], flush=True)
        return dest
    with concurrent.futures.ThreadPoolExecutor(max_workers=6) as pool:
        paths = list(pool.map(download, summary))
    for number, path in enumerate(paths, 1):
        if number == 1 or number % 10 == 0:
            print(f'Extracting SDK {number}/{len(paths)}', flush=True)
        with tarfile.open(path) as archive:
            members = [m for m in archive if sdk_member(m)]
            archive.extractall(directory, members=members, filter='data')
    print('SDK extracted to ' + str(directory.resolve()), flush=True)

if __name__ == '__main__':
    main()
