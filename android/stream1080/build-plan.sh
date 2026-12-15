#!/usr/bin/env bash
# G7 source compile/fixture audit only. This script has no APK, signing or device path.
set -euo pipefail
umask 077
[[ $# == 2 ]] || { echo "usage: $0 FIXTURE_DIR NEW_QA_OUTPUT" >&2; exit 2; }
root="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
out="$(realpath -m "$2")"
fixture="$(realpath "$1")"
sdk="${ANDROID_SDK_ROOT:?local SDK is required}"
platform="$sdk/platforms/android-35/android.jar"
mkdir "$out"
mkdir "$out/classes" "$out/desktop" "$out/dex"
python3 - "$fixture" "$out/BundlePins.java" <<'PY'
from pathlib import Path
import hashlib
import json
import sys
fixture, result = map(Path, sys.argv[1:])
pins = {
    "main10-1920x1080-288.mp4": "6774e1354d9bedbfdfc48bb1ea4f5a2d0b13b1bd95c836f081dd50af9d7f3897",
    "p010-witness.json": "8d61860ada2ce25ae0ba7460e2122fe2675d2f6a821f435df16ab4b183aba7e6",
    "display-reference.json": "b1eb7e033a2a17c84c64a9a70b71af25f21dd4f1407f9b1e602a66f6e2e7f8b0",
}
for name, sha in pins.items():
    path = fixture / name
    if not path.is_file() or path.is_symlink() or hashlib.sha256(path.read_bytes()).hexdigest() != sha:
        raise SystemExit("fixture SHA mismatch: " + name)
p = json.loads((fixture / "p010-witness.json").read_bytes())
d = json.loads((fixture / "display-reference.json").read_bytes())
assert p["total_frames"] == 288 and p["time_base"] == "1/24000" and p["fps"] == "24/1"
assert d["output_width"] == 384 and d["output_height"] == 216 and d["pixel_limit"] == 1
for i in range(3):
    assert p["records"][i]["pts_us_floor"] == d["records"][i]["pts_us_floor"] == (i * 1000000 // 24)
    assert {(pixel[0], pixel[1]) for pixel in d["records"][i]["samples"]} == {(x, y) for x in range(189,195) for y in range(105,111)}
result.write_text("""package dev.hdr210.stream1080;
final class BundlePins {
    static final boolean APPROVED_LOCAL_BUNDLE = false;
    static final String[] NAMES = {};
    static final long[] LENGTHS = {};
    static final String[] SHA = {};
}
""")
print("Pinned public synthetic fixture metadata and first three witnesses verified; no assets copied")
PY
"${JAVA_HOME:?}/bin/javac" --release 8 -encoding UTF-8 -Xlint:all -Werror -d "$out/desktop" \
  "$root/java/dev/hdr210/stream1080/"{GateFailure,Metrics}.java "$root/tests/MetricsTest.java"
"$JAVA_HOME/bin/java" -cp "$out/desktop" dev.hdr210.stream1080.MetricsTest
mapfile -t java_source < <(find "$root/java" -type f -name '*.java' | LC_ALL=C sort)
"$JAVA_HOME/bin/javac" --release 8 -encoding UTF-8 -Xlint:all -Werror -cp "$platform" -d "$out/classes" \
  "$out/BundlePins.java" "${java_source[@]}"
mapfile -t classes < <(find "$out/classes" -type f -name '*.class' | LC_ALL=C sort)
"$sdk/build-tools/35.0.0/d8" --min-api 33 --lib "$platform" --output "$out/dex" "${classes[@]}"
test -s "$out/dex/classes.dex"
test -z "$(find "$out" -type f \( -name '*.apk' -o -name '*.jks' -o -name '*.so' -o -name '*.spv' -o -name '*.mp4' \) -print -quit)"
echo "PASS: API35 Java and Android DEX only; owner bundle deliberately disabled; no APK/device/signing"
