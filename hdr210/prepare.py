"""Prepare pinned, isolated build inputs on Windows."""
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import tarfile
import tempfile
import zipfile

from fetch_mpv_sdk import fetch, install

HERE = Path(__file__).resolve().parent
LOCK = json.loads((HERE / 'sources.lock.json').read_text(encoding='utf-8'))


def digest(path):
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def git(repo, *args):
    return subprocess.check_output(['git', '-C', str(repo), *args], text=True).strip()


def sources(root, download, modernz, config_checkout):
    repos = {}
    for name, commit in LOCK['repositories'].items():
        if name == 'mpv.config' and not modernz:
            continue
        path = root / name
        if name == 'mpv.config' and not path.exists():
            path = config_checkout
        if (download or name == 'mpv.config') and not path.exists():
            path.parent.mkdir(exist_ok=True, parents=True)
            with tempfile.TemporaryDirectory(dir=path.parent) as temp:
                checkout = Path(temp) / name
                url = f"https://github.com/{LOCK['owner']}/{name}.git"
                subprocess.run(['git', 'init', '-q', checkout], check=True)
                git(checkout, 'remote', 'add', 'origin', url)
                fetch_options = ['--depth=1', '--no-tags']
                if name == 'mpv.config':
                    fetch_options.append('--filter=blob:none')
                    git(checkout, 'sparse-checkout', 'set', 'src/common', 'src/modernz')
                git(checkout, 'fetch', *fetch_options, 'origin', commit)
                git(checkout, 'checkout', '-q', '--detach', commit)
                checkout.rename(path)
        if not (path / '.git').exists():
            raise FileNotFoundError(f'{path} missing. Use -FetchSources or -SourceRoot.')
        if git(path, 'rev-parse', 'HEAD') != commit or git(path, 'status', '--porcelain'):
            raise RuntimeError(f'{path} must be clean at {commit}. Use a fresh -SourceRoot with -FetchSources.')
        repos[name] = path
    return repos


def archive(cache, key):
    spec = LOCK[key]
    dest = cache / spec['url'].rsplit('/', 1)[1]
    if not dest.exists():
        data = fetch(spec['url'])
        if hashlib.sha256(data).hexdigest() != spec['sha256']:
            raise ValueError(f'Download digest mismatch: {key}')
        with tempfile.NamedTemporaryFile(dir=cache, delete=False) as tmp:
            tmp.write(data)
        Path(tmp.name).replace(dest)
    if digest(dest) != spec['sha256']:
        raise ValueError(f'Invalid archive: {dest}')
    return dest


def sdk_root(cache):
    # Publish a complete SDK only after every archive has passed digest verification.
    key = digest(HERE / 'packages.json') + '-' + digest(HERE / 'fetch_mpv_sdk.py')[:12]
    target = cache / 'sdk' / key
    if not target.exists():
        target.parent.mkdir(parents=True, exist_ok=True)
        packages = json.loads((HERE / 'packages.json').read_text(encoding='utf-8'))
        with tempfile.TemporaryDirectory(dir=target.parent) as temp:
            install(Path(temp), packages, cache / 'packages')
            try:
                Path(temp, 'ucrt64').rename(target)
            except FileExistsError:
                if not target.is_dir():
                    raise
    return target


def dependencies(cache, run, vulkan, execute):
    cache.mkdir(parents=True, exist_ok=True)
    sdk = sdk_root(cache)
    native = run / 'native.ini'
    native.write_text(f"[binaries]\npython3 = '{Path(sys.executable).as_posix()}'\n", encoding='utf-8')
    lua = run / 'lua'
    lua.mkdir()
    with tarfile.open(archive(cache, 'lua')) as bundle:
        bundle.extractall(lua, filter='data')
    src = lua / 'lua-5.2.4/src'
    files = sorted(p for p in src.glob('*.c') if p.name not in ('lua.c', 'luac.c'))
    execute(['gcc', '-O2', '-std=gnu99', '-c', *files], cwd=lua)
    execute(['ar', 'rcs', 'liblua52.a', *sorted(lua.glob('*.o'))], cwd=lua)
    (lua / 'lua52.pc').write_text(
        f'Name: Lua 5.2\nDescription: Lua embedded scripting\nVersion: 5.2.4\n'
        f'Cflags: -I"{src.as_posix()}"\nLibs: -L"{lua.as_posix()}" -llua52\n', encoding='utf-8')
    if vulkan:
        with tarfile.open(archive(cache, 'headers')) as bundle:
            bundle.extractall(run, members=[m for m in bundle if m.name.startswith('ucrt64/include/')],
                              filter='data')
        headers = run / 'ucrt64/include'
        loader = (sdk / 'lib/pkgconfig/vulkan.pc').read_text(encoding='utf-8')
        version = next(line for line in loader.splitlines() if line.startswith('Version:'))
        (lua / 'vulkan.pc').write_text(
            f'Name: Vulkan-Loader\nDescription: Vulkan Loader\n{version}\n'
            f'Libs: -L"{sdk.as_posix()}/lib" -lvulkan-1\nCflags: -I"{headers.as_posix()}"\n',
            encoding='utf-8')
        with zipfile.ZipFile(archive(cache, 'dxc')) as bundle:
            for name in bundle.namelist():
                if name.startswith('bin/x64/'):
                    bundle.extract(name, run / 'dxc')
    return sdk
