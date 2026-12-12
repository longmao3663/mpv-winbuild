"""Restore locked HDR210 inputs from a private GitHub Release or a local ZIP."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import tarfile
import tempfile
import time
import urllib.error
import urllib.request
import zipfile

from pack_dependencies import packages
from prepare import HERE, LOCK, digest

RELEASE = json.loads((HERE / 'dependencies.lock.json').read_text(encoding='utf-8'))


def credentials():
    token = os.environ.get('HDR210_READ_TOKEN') or os.environ.get('GH_TOKEN')
    if token:
        return token
    result = subprocess.run(
        ['git', 'credential', 'fill'], text=True, capture_output=True,
        input=f"protocol=https\nhost=github.com\npath={RELEASE['repo']}.git\n\n")
    fields = dict(line.split('=', 1) for line in result.stdout.splitlines() if '=' in line)
    if result.returncode or not fields.get('password'):
        raise RuntimeError('Sign in with Git Credential Manager or set HDR210_READ_TOKEN')
    return fields['password']


def download(path):
    api = 'https://api.github.com/repos/' + RELEASE['repo'] + '/releases/'
    token = credentials()

    def request(endpoint, accept):
        req = urllib.request.Request(api + endpoint, headers={'Accept': accept})
        # GitHub redirects asset requests to a signed storage URL.
        req.add_unredirected_header('Authorization', 'Bearer ' + token)
        return urllib.request.urlopen(req, timeout=120)

    for attempt in range(3):
        try:
            with request('tags/' + RELEASE['tag'], 'application/vnd.github+json') as response:
                release = json.load(response)
            assets = [a for a in release['assets'] if a['name'] == RELEASE['asset']]
            if len(assets) != 1 or assets[0]['state'] != 'uploaded':
                raise ValueError('Expected dependency asset is missing from Release')
            with request(f"assets/{int(assets[0]['id'])}", 'application/octet-stream') as src:
                with path.open('wb') as dst:
                    shutil.copyfileobj(src, dst, 1024 * 1024)
            if path.stat().st_size == assets[0]['size']:
                return
        except urllib.error.HTTPError as exc:
            if exc.code in (401, 403, 404):
                raise RuntimeError(f"Cannot read {RELEASE['repo']} Release {RELEASE['tag']} "
                                   f"(HTTP {exc.code}). Check Contents read access.") from None
            if exc.code < 500:
                raise
        except (urllib.error.URLError, ConnectionError, TimeoutError):
            pass
        time.sleep(2 ** attempt)
    raise RuntimeError('Dependency download failed. Check connectivity or use -DependencyArchive.')


def restore(cache, archive=None):
    if RELEASE['civetweb'] != LOCK['civetweb']:
        raise ValueError('Update the dependency Release for this CivetWeb revision')
    expected = packages()
    expected['civetweb.tar.gz'] = RELEASE['civetweb_sha256']
    missing = [name for name, sha in expected.items()
               if not (cache / name).is_file() or digest(cache / name) != sha]
    if not missing and archive is None:
        print(f'All {len(expected)} cached dependencies verified', flush=True)
        return
    cache.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=cache) as work:
        stage = Path(work)
        if archive is None:
            print(f"Downloading {RELEASE['repo']} {RELEASE['tag']}", flush=True)
            archive = stage / RELEASE['asset']
            download(archive)
        if digest(archive) != RELEASE['sha256']:
            raise ValueError('Dependency ZIP SHA-256 mismatch')
        with zipfile.ZipFile(archive) as bundle:
            if sorted(bundle.namelist()) != sorted(expected):
                raise ValueError('Unexpected dependency ZIP contents')
            for name in missing:
                path = stage / name
                path.parent.mkdir(parents=True, exist_ok=True)
                with bundle.open(name) as src, path.open('wb') as dst:
                    shutil.copyfileobj(src, dst)
                if digest(path) != expected[name]:
                    raise ValueError('Dependency SHA-256 mismatch: ' + name)
        # Validate every input before publishing any replacement.
        for name in missing:
            dest = cache / name
            dest.parent.mkdir(parents=True, exist_ok=True)
            (stage / name).replace(dest)
    print(f'Restored {len(missing)} files, verified {len(expected)} dependencies', flush=True)


def prepare_civetweb(cache, mpv):
    src = cache / 'civetweb.tar.gz'
    target = mpv / 'subprojects/cinema-civetweb'
    if target.exists() or not src.exists():
        return
    if RELEASE['civetweb'] != LOCK['civetweb'] or digest(src) != RELEASE['civetweb_sha256']:
        raise ValueError('Invalid cached CivetWeb source')
    with tempfile.TemporaryDirectory(dir=target.parent) as work:
        checkout = Path(work) / target.name
        with tarfile.open(src) as bundle:
            bundle.extractall(checkout, filter='data')
        patch = mpv / 'subprojects/packagefiles/cinema-civetweb/meson.build'
        shutil.copy2(patch, checkout / 'meson.build')
        checkout.rename(target)
    print('Prepared CivetWeb from verified dependency cache', flush=True)
