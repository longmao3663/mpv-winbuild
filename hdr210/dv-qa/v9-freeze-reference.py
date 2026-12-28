"""Verify the pinned read-only Kodi checkout. Optionally export a new offline build tree."""
import argparse
import csv
import hashlib
from pathlib import Path
import subprocess

PIN = "f7ea38387c3958a4a9938b163d6b3074ba0ade60"
UPSTREAM = "kodi-tvled-0.1/upstream/"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("checkout", type=Path)
    parser.add_argument("--export", type=Path)
    args = parser.parse_args()
    root = args.checkout.resolve(strict=True)

    def git(*command):
        return subprocess.check_output(["git", "-c", "safe.directory=" + root.as_posix(),
                                        "-C", str(root), *command])

    if git("rev-parse", "HEAD").decode().strip() != PIN:
        raise SystemExit("Unexpected Kodi revision")
    if args.export and args.export.resolve().is_relative_to(root):
        raise SystemExit("Cannot export into frozen checkout")
    files = {}
    for record in git("ls-tree", "-rz", PIN).split(b"\0"):
        if not record:
            continue
        meta, path = record.split(b"\t", 1)
        mode, kind, blob = meta.split()
        name = path.decode()
        file = root / name
        if kind != b"blob" or mode not in (b"100644", b"100755") or not file.resolve().is_relative_to(root):
            raise SystemExit("Unexpected tree entry " + name)
        data = file.read_bytes()
        if hashlib.sha1(b"blob %d\0" % len(data) + data).hexdigest() != blob.decode():
            raise SystemExit("Checkout byte mismatch " + name)
        files[name] = data
    seen = set()
    rows = csv.DictReader(files[UPSTREAM + "MANIFEST.tsv"].decode().splitlines(), delimiter="\t")
    for row in rows:
        name = UPSTREAM + row["path"]
        data = files[name]
        if len(data) != int(row["bytes"]) or hashlib.sha256(data).hexdigest() != row["sha256"]:
            raise SystemExit("Upstream mismatch " + name)
        seen.add(name)
    if len(seen) != 63:
        raise SystemExit("Unexpected upstream file count")
    if args.export:
        args.export.mkdir(parents=True, exist_ok=False)
        for name, data in files.items():
            dst = args.export / name
            dst.parent.mkdir(parents=True, exist_ok=True)
            dst.write_bytes(data)
    print(PIN, "tracked", len(files), "upstream", len(seen))


if __name__ == "__main__":
    main()
