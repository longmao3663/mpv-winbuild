#!/usr/bin/env python3
"""Host-only negative tests; creates no APK and does not contact an Android device."""
from pathlib import Path
from tempfile import TemporaryDirectory
import hashlib
import os
import subprocess
import sys
import xml.etree.ElementTree as ET

sys.dont_write_bytecode = True
from bundle import pin_rows, read_exact, reject_names


def denied(action):
    try:
        action()
    except (ValueError, FileNotFoundError):
        return
    raise AssertionError("negative case wrongly accepted")


root = Path(__file__).resolve().parent
expected = ["AndroidManifest.xml", "classes.dex", "lib/arm64-v8a/libhdr210_g6.so"]
expected += ["assets/owner-g6/" + name for name in pin_rows()]
reject_names(expected)
denied(lambda: reject_names(expected + ["assets/owner-g6/oracle.p010"]))
denied(lambda: reject_names(expected + [expected[-1]]))
denied(lambda: reject_names(expected[:-1]))
denied(lambda: reject_names(expected + ["secrets.txt"]))
denied(lambda: reject_names(expected + ["lib/x86_64/libhdr210_g6.so"]))
with TemporaryDirectory() as staging:
    work = Path(staging)
    f = work / "test"
    f.write_bytes(b"abc")
    sha = hashlib.sha256(b"abc").hexdigest()
    assert read_exact(f, 3, sha) == b"abc"
    denied(lambda: read_exact(f, 2, sha))
    f.write_bytes(b"abd")
    denied(lambda: read_exact(f, 3, sha))
    denied(lambda: read_exact(work / "missing", 3, sha))
    (work / "link").symlink_to(f)
    denied(lambda: read_exact(work / "link", 3, sha))
    env = {k: v for k, v in os.environ.items() if k != "HDR210_LOCAL_OWNER"}
    cmd = [str(root / "build-owner.sh"), "--build"] + ["not-opened"] * 5 + [str(work / "blocked"), "key", "alias"]
    result = subprocess.run(cmd, env=env, capture_output=True, text=True, check=False)
    assert result.returncode == 3 and not (work / "blocked").exists()

manifest = ET.parse(root / "AndroidManifest.xml").getroot()
ns = "{http://schemas.android.com/apk/res/android}"
assert not manifest.findall("uses-permission")
app = manifest.find("application")
assert app.get(ns + "debuggable") == "false" and app.get(ns + "allowBackup") == "false"
activity, = app.findall("activity")
assert activity.get(ns + "name") == "dev.hdr210.hardwarebridge.OwnerActivity"
assert activity.find("intent-filter/category").get(ns + "name") == "android.intent.category.LAUNCHER"
print("PASS: 10 negative content/permission cases; owner manifest has one launcher and no permissions")
