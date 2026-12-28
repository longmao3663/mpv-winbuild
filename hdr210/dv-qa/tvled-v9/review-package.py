"""Check a local P0-P4 QA archive without extracting or launching it."""
import hashlib
import json
from pathlib import Path
import sys
from zipfile import ZipFile

root = Path(__file__).resolve().parents[4]
core = root / "qa/v9-core"
baseline = root / "dist/2.4.1-v8-a3537c1-cb1hdr10-dual.zip"


def require(condition, message):
    if not condition:
        raise SystemExit(message)


def member(z, name):
    paths = [p for p in z.namelist() if p.casefold() == name.casefold()]
    require(len(paths) == 1, "Expected one root member " + name)
    return z.read(paths[0])


def digest(b):
    return hashlib.sha256(b).hexdigest()


report = json.loads((core / "verified.json").read_text())
pin = digest((core / "yu-tvled-v9.exe").read_bytes())
require(pin == report["sha256"], "Stale offline evidence")
with ZipFile(sys.argv[1]) as pkg, ZipFile(baseline) as previous:
    require(pkg.testzip() is None, "CRC check failed")
    require(len({p.casefold() for p in pkg.namelist()}) == len(pkg.namelist()), "Duplicate names")
    require(digest(member(pkg, "yu-tvled-v9.exe")) == pin, "Different V9 executable")
    require(pin.encode() in member(pkg, "data/app.so").lower(), "Missing Dart pin")
    require(member(pkg, "YUPlayer.exe").startswith(b"MZ"), "Missing player")
    manifest=json.loads(member(pkg,"v9-build-manifest.json"))
    if manifest.get("pattern_test_sha256"):
        pattern_pin=manifest["pattern_test_sha256"]
        require(pattern_pin=="5ecc72a70a14af909e038b7c853ac02942237aebd2c4a66df2ebb96ea9e6e266", "Unknown original pattern pin")
        require(digest((root/"qa/v9-pattern/KodiTvled-WCG-HDR42212-Off.exe").read_bytes())==pattern_pin, "External original pattern mismatch")
        require(pattern_pin.encode() in member(pkg,"data/app.so").lower(), "Missing compiled pattern pin")
    for name in ("libmpv-2.dll", "avcodec-63.dll", "avformat-63.dll", "avutil-61.dll"):
        data = member(pkg, name)
        require(data == member(previous, name), "Engine changed " + name)
        print(name, digest(data))
    print("Checked", len(pkg.namelist()), "archive entries. V9 pin", pin)
