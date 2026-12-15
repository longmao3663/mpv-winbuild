#!/usr/bin/env bash
# Local-only debug APK. No fixtures or recovered shader/profile assets are packaged.
set -euo pipefail
umask 077
[[ $# = 3 ]] || { echo "usage: $0 x86_64|arm64-v8a FROZEN_NATIVE_SO NEW_PRIVATE_OUTPUT_DIR" >&2; exit 2; }
abi=$1
case "$abi" in
  x86_64) machine='Advanced Micro Devices X86-64'; want=a0a86422db0552c1b741254c7348f87ee3248e48c9ccf597f26c0af9c677ce81 ;;
  arm64-v8a) machine='AArch64'; want=2ccdbf2bcbab29b8eff42c70d2e93c62eb8814fae1db31ca6b0f063f384a8808 ;;
  *) exit 2 ;;
esac
root="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
native="$(realpath "$2")"
out="$(realpath -m "$3")"
[[ "$(sha256sum "$native" | cut -d' ' -f1)" == "$want" ]]
sdk="${ANDROID_SDK_ROOT:?use the isolated Android toolchain}"
b="$sdk/build-tools/35.0.0"
platform="$sdk/platforms/android-35/android.jar"
readelf="$sdk/ndk/27.3.13750724/toolchains/llvm/prebuilt/linux-x86_64/bin/llvm-readelf"
"$readelf" -h "$native" | grep -F "$machine"
"$readelf" -d "$native" | grep -F '[libvulkan.so]'
if "$readelf" -d "$native" | grep -Ei 'libavcodec|libavformat|libavutil'; then exit 4; fi
mkdir "$out"
mkdir "$out/dex" "$out/classes"
mapfile -t src < <(find "$root/java" -name '*.java' -type f | LC_ALL=C sort)
"${JAVA_HOME:?}/bin/javac" --release 8 -Xlint:all -Werror -cp "$platform" -d "$out/classes" "${src[@]}"
mapfile -t classes < <(find "$out/classes" -name '*.class' -type f | LC_ALL=C sort)
"$b/d8" --min-api 31 --lib "$platform" --output "$out/dex" "${classes[@]}"
"$b/aapt2" link -I "$platform" --manifest "$root/AndroidManifest.xml" -o "$out/base.apk" \
  --min-sdk-version 31 --target-sdk-version 35 --version-code 1 --version-name 0.1-g6-private
python3 - "$out" "$abi" "$native" <<'PY'
from pathlib import Path
import sys, zipfile
out=Path(sys.argv[1])
with zipfile.ZipFile(out/"base.apk","a",compression=zipfile.ZIP_STORED) as z:
    z.write(out/"dex/classes.dex","classes.dex")
    z.write(sys.argv[3],f"lib/{sys.argv[2]}/libhdr210_g6.so")
    assert not any(n.startswith("assets/") for n in z.namelist())
PY
"$b/zipalign" -P 16 -f 4 "$out/base.apk" "$out/aligned.apk"
"$JAVA_HOME/bin/keytool" -genkeypair -keystore "$out/private-debug.jks" -storepass android \
  -keypass android -alias hdr210g6private -keyalg RSA -keysize 2048 -validity 90 \
  -dname 'CN=Local Private G6 QA' >/dev/null 2>&1
"$b/apksigner" sign --ks "$out/private-debug.jks" --ks-pass pass:android --key-pass pass:android \
  --out "$out/g6-private.apk" "$out/aligned.apk"
"$b/apksigner" verify --verbose "$out/g6-private.apk"
permissions="$("$b/aapt" dump permissions "$out/g6-private.apk")"
printf '%s\n' "$permissions"
! grep -Fq uses-permission <<<"$permissions"
sha256sum "$out/g6-private.apk"
