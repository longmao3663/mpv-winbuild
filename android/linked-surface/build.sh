#!/usr/bin/env bash
# Uses only the existing isolated toolchain. Its generated debug key and APK are test-only.
set -euo pipefail
[[ $# = 2 || $# = 3 ]] || {
    echo "usage: $0 FROZEN_X86_64_LINKED_SO NEW_OUTPUT_DIRECTORY [FROZEN_FFMPEG_LIB_DIRECTORY]" >&2; exit 2;
}
root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
native=$(realpath "$1")
out=$(realpath -m "$2")
sdk="${ANDROID_SDK_ROOT:?source the isolated Android toolchain env first}"
ndk="$sdk/ndk/27.3.13750724"
bt="$sdk/build-tools/35.0.0"
platform="$sdk/platforms/android-35/android.jar"
mkdir "$out"
mkdir -p "$out"/{compiled,lib/x86_64,dex}
readelf="$ndk/toolchains/llvm/prebuilt/linux-x86_64/bin/llvm-readelf"
"$readelf" -h "$native" | grep -F 'Advanced Micro Devices X86-64'
"$readelf" -d "$native" | grep -F '[libvulkan.so]'
cp "$native" "$out/lib/x86_64/libhdr210_linked.so"
if [[ $# = 3 ]]; then
    ff=$(realpath "$3")
    for lib in libavformat.so libavcodec.so libavutil.so; do
        "$readelf" -h "$ff/$lib" | grep -F 'Advanced Micro Devices X86-64'
        "$readelf" -d "$ff/$lib" | grep -E "SONAME.*\[$lib\]"
        cp "$ff/$lib" "$out/lib/x86_64/$lib"
    done
elif "$readelf" -d "$native" | grep -E 'NEEDED.*\[libav(format|codec|util)\.so\]'; then
    echo "encoded native library requires its verified FFmpeg shared library closure" >&2
    exit 2
fi
"$JAVA_HOME/bin/javac" --release 8 -Xlint:all -Werror -cp "$platform" \
   -d "$out/compiled" "$root/java/dev/hdr210/linkedsurface/ProbeActivity.java"
mapfile -t classes < <(find "$out/compiled" -name '*.class' -type f | sort)
"$bt/d8" --min-api 26 --lib "$platform" --output "$out/dex" "${classes[@]}"
"$bt/aapt2" link -o "$out/base.apk" -I "$platform" --manifest "$root/AndroidManifest.xml" \
   --min-sdk-version 26 --target-sdk-version 35 --version-code 1 --version-name 0.1-private-linked-sdr
python3 - "$out" <<'PY'
from pathlib import Path
import sys,zipfile
p=Path(sys.argv[1])
with zipfile.ZipFile(p/"base.apk","a",compression=zipfile.ZIP_STORED) as z:
    z.write(p/"dex/classes.dex","classes.dex")
    for lib in sorted((p/"lib/x86_64").glob("*.so")):
        z.write(lib,"lib/x86_64/"+lib.name)
PY
"$bt/zipalign" -P 16 -f 4 "$out/base.apk" "$out/aligned.apk"
"$JAVA_HOME/bin/keytool" -genkeypair -keystore "$out/private-debug.jks" -storepass android \
   -keypass android -alias hdr210linkedx86private -keyalg RSA -keysize 2048 -validity 90 \
   -dname 'CN=Local HDR210 Linked Surface QA' >/dev/null 2>&1
"$bt/apksigner" sign --ks "$out/private-debug.jks" --ks-pass pass:android --key-pass pass:android \
   --out "$out/linked-surface.apk" "$out/aligned.apk"
"$bt/apksigner" verify --verbose "$out/linked-surface.apk"
"$bt/aapt2" dump badging "$out/linked-surface.apk" | grep -E '^(package|sdkVersion|targetSdkVersion|native-code|launchable-activity)'
sha256sum "$out/linked-surface.apk" "$out"/lib/x86_64/*.so
