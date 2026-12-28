# SPDX-License-Identifier: GPL-2.0-or-later
"""Verify the byte-exact minimal Kodi source vendor inside mpv; no old checkout or export."""
import argparse
import hashlib
import json
from pathlib import Path

REFERENCE = 'f7ea38387c3958a4a9938b163d6b3074ba0ade60'
UPSTREAM = 'aced1f308b000d6d614442b103107ee533aa7fad'
MANIFEST_SHA256 = '63cb07fa291f6484165a0e51762cb22bb202bca09a9be0cf42bd7ad8d6d65052'

def sha(data):
    return hashlib.sha256(data).hexdigest()

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('vendor', type=Path)
    args = parser.parse_args()
    root = args.vendor.resolve(strict=True)
    raw = (root/'VENDOR-MANIFEST.json').read_bytes()
    if sha(raw) != MANIFEST_SHA256:
        raise SystemExit('Unexpected vendor manifest')
    manifest = json.loads(raw)
    if manifest['schema'] != 1 or manifest['reference_commit'] != REFERENCE or manifest['upstream_commit'] != UPSTREAM:
        raise SystemExit('Unexpected Kodi revision')
    expected = {'README.md', '.gitattributes', 'VENDOR-MANIFEST.json'}
    for row in manifest['files']:
        name = row['path']
        path = root/name
        resolved = path.resolve(strict=True)
        if name in expected or not resolved.is_relative_to(root) or not path.is_file():
            raise SystemExit('Invalid vendor entry '+name)
        raw = path.read_bytes()
        blob = hashlib.sha1(b'blob '+str(len(raw)).encode()+bytes([0])+raw).hexdigest()
        if len(raw) != row['bytes'] or sha(raw) != row['sha256'] or blob != row['git_blob_sha1']:
            raise SystemExit('Kodi source byte mismatch '+name)
        expected.add(name)
    actual = {p.relative_to(root).as_posix() for p in root.rglob('*') if p.is_file()}
    if actual != expected:
        raise SystemExit('Unlisted/missing vendor files: '+str(sorted(actual ^ expected)))
    print(REFERENCE, 'vendored', len(manifest['files']), 'original source/notice files verified')

if __name__ == '__main__':
    main()
