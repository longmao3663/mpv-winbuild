"""Create a versioned dependency bundle from verified, locked inputs."""
import argparse
import json
from pathlib import Path
import subprocess
import tempfile
import zipfile

from prepare import LOCK, HERE, digest, git


def packages():
    result = {'packages/' + p['file']: p['sha256']
              for p in json.loads((HERE / 'packages.json').read_text(encoding='utf-8'))}
    for key in ('lua', 'dxc', 'headers'):
        spec = LOCK[key]
        result[spec['url'].rsplit('/', 1)[1]] = spec['sha256']
    return result


def create(cache, civet, output):
    if git(civet, 'rev-parse', 'HEAD') != LOCK['civetweb']:
        raise ValueError('Unexpected CivetWeb commit')
    output.mkdir(parents=True, exist_ok=False)
    archive = output / 'hdr210-deps.zip'
    files = packages()
    with tempfile.TemporaryDirectory(dir=output) as tmp:
        src = Path(tmp) / 'civetweb.tar.gz'
        subprocess.run(['git', '-C', civet, 'archive', '--format=tar.gz', '-o', src.resolve(),
                        LOCK['civetweb'], 'LICENSE.md', 'include', 'src'], check=True)
        files[src.name] = digest(src)
        with zipfile.ZipFile(archive, 'x') as bundle:
            for name, expected in sorted(files.items()):
                path = src if name == src.name else cache / name
                if digest(path) != expected:
                    raise ValueError('Invalid dependency: ' + name)
                bundle.writestr(zipfile.ZipInfo(name), path.read_bytes())
    manifest = dict(asset=archive.name, sha256=digest(archive), civetweb=LOCK['civetweb'],
                    files=files)
    (output / 'manifest.json').write_text(json.dumps(manifest, indent=2, sort_keys=True) + '\n',
                                          encoding='utf-8', newline='\n')
    print(f'{len(files)} entries, {archive.stat().st_size} bytes, SHA256 {manifest["sha256"]}')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('cache', type=Path)
    parser.add_argument('civetweb_checkout', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    create(args.cache, args.civetweb_checkout, args.output)
