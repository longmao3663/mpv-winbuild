#!/usr/bin/env bash
# Standalone; no Gradle, keystore, signing, network, installation or device access.
set -euo pipefail
umask 077
cd "$(dirname "$0")"
: "${ANDROID_SDK_ROOT:?Source the isolated Android toolchain first}"
root="${HDR210_ANDROID_TOOLCHAIN:-$ANDROID_SDK_ROOT/..}"
bt="$ANDROID_SDK_ROOT/build-tools/35.0.0"
sdk="$ANDROID_SDK_ROOT/platforms/android-35/android.jar"
bin="$ANDROID_SDK_ROOT/ndk/27.3.13750724/toolchains/llvm/prebuilt/linux-x86_64/bin"
outdir="${PROBE_OUTPUT_DIR:-$root/evidence}"
mkdir -p "$outdir"
out=$(mktemp -d "$outdir/pq-local.XXXXXX")
out=$(cd "$out" && pwd)
echo "Local unsigned output: $out"
mkdir -p "$out/classes" "$out/dex"
javac --release 8 -Xlint:deprecation -Werror -encoding UTF-8 -cp "$sdk" -d "$out/classes" ProbeActivity.java
jar cf "$out/probe.jar" -C "$out/classes" .
"$bt/d8" --min-api 29 --lib "$sdk" --output "$out/dex" "$out/probe.jar"
"$bt/aapt2" link -I "$sdk" --manifest AndroidManifest.xml -o "$out/resources.apk"
for pair in arm64-v8a:aarch64 armeabi-v7a:armv7a x86_64:x86_64; do
    abi=${pair%:*}
    arch=${pair#*:}
    compiler="$bin/$arch-linux-android29-clang"
    if [[ $arch == armv7a ]]; then compiler="$bin/armv7a-linux-androideabi29-clang"; fi
    lib="$out/lib/$abi/libpqprobe.so"
    mkdir -p "$(dirname "$lib")"
    "$compiler" -std=c11 -O2 -Wall -Wextra -Werror -fPIC -fvisibility=hidden -shared \
        -Wl,-z,defs -Wl,-z,max-page-size=16384 -Wl,-z,relro,-z,now \
        -Wl,-soname,libpqprobe.so -o "$lib" pq_probe.c -landroid -lnativewindow -lvulkan -lm
    "$bin/llvm-nm" -D --defined-only "$lib" | awk '{print $3}' | LC_ALL=C sort > "$out/$abi.exports"
    diff -u <(printf 'Java_dev_hdr210_pqprobe_ProbeActivity_%sProbe\n' create free show) "$out/$abi.exports"
    "$bin/llvm-readelf" -lW "$lib" | awk '$1=="LOAD" {++i;if ($NF!="0x4000") exit 1} END {if(!i) exit 1}'
    echo "$abi: 3 expected JNI exports, 16 KiB LOAD alignment"
done
python3 - "$out" <<'PY'
from pathlib import Path
import sys, zipfile
d = Path(sys.argv[1])
with zipfile.ZipFile(d/'resources.apk','a',compression=zipfile.ZIP_STORED) as z:
    z.write(d/'dex/classes.dex','classes.dex')
    for so in sorted((d/'lib').glob('*/libpqprobe.so')):
        z.write(so,so.relative_to(d))
PY
apk="$out/PQ-Step-Lab-unsigned.apk"
"$bt/zipalign" -P 16 -f 4 "$out/resources.apk" "$apk"
"$bt/zipalign" -c -P 16 4 "$apk"
"$bt/aapt" dump badging "$apk" > "$out/badging.txt"
grep -E "^(package:|sdkVersion:|targetSdkVersion:|launchable-activity:|native-code:)" "$out/badging.txt"
grep -q "launchable-activity: name='dev.hdr210.pqprobe.ProbeActivity'" "$out/badging.txt"
if grep -q '^uses-permission' "$out/badging.txt"; then echo "Unexpected permission"; exit 1; fi
python3 - "$apk" <<'PY'
import sys, zipfile, struct
from pathlib import Path
f=Path(sys.argv[1])
with zipfile.ZipFile(f) as z:
    assert z.testzip() is None
    names={'lib/'+abi+'/libpqprobe.so' for abi in ['x86_64','arm64-v8a','armeabi-v7a']}
    assert set(z.namelist()) == names|{'classes.dex','AndroidManifest.xml','resources.arsc'}
    assert len(z.namelist())==6
    assert all(z.getinfo(n).compress_type==zipfile.ZIP_STORED for n in names)
    assert f.read_bytes()[z.start_dir-16:z.start_dir] != b'APK Sig Block 42'
print("Unsigned archive PASS: manifest + resource table + DEX + 3 SOs only; no permissions or signature")
PY
sha256sum "$apk"
