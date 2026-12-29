# SPDX-License-Identifier: GPL-2.0-or-later
"""Verify the byte-exact minimal Kodi source vendor inside mpv; no old checkout or export."""
import argparse
import hashlib
import json
import re
from pathlib import Path

REFERENCE = 'f7ea38387c3958a4a9938b163d6b3074ba0ade60'
UPSTREAM = 'aced1f308b000d6d614442b103107ee533aa7fad'
MANIFEST_SHA256 = 'e92f670a7ee5bf5cf2828912a621c5f7144c125154eda4f4ebf6e1c9f2709615'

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
    # Verify shader include closure as well as file identity. A valid
    # manifest can otherwise still omit a transitive source dependency.
    for source in root.glob("upstream/system/shaders/*.hlsl"):
        for include in re.findall(r'^\s*#include\s+"([^"]+)"',source.read_text(encoding="utf-8"),re.M):
            child=(source.parent/include).resolve(strict=True)
            if not child.is_relative_to(root) or child.relative_to(root).as_posix() not in expected:
                raise SystemExit("missing/untracked shader include: "+include)
    print(REFERENCE, 'vendored', len(manifest['files']), 'original source/notice files verified')

if __name__ == '__main__':
    main()
