#!/usr/bin/env bash
# Readiness APK only; no downloads, generated files in Git, or external signing credentials.
set -euo pipefail
[[ $# = 1 ]] || { echo "usage: $0 NEW_OUTPUT_DIRECTORY" >&2; exit 2; }
root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
out=$(realpath -m "$1")
sdk="${ANDROID_SDK_ROOT:?source isolated Android SDK first}"
java="${JAVA_HOME:?source isolated JDK first}"
ndk="$sdk/ndk/27.3.13750724"
bt="$sdk/build-tools/35.0.0"
platform="$sdk/platforms/android-35/android.jar"
tc="$ndk/toolchains/llvm/prebuilt/linux-x86_64/bin"
mkdir "$out"
mkdir "$out"/{compiled,classes,lib}
for abi in x86_64 arm64-v8a armeabi-v7a; do
    case "$abi" in
      x86_64) compiler=x86_64-linux-android24-clang;;
      arm64-v8a) compiler=aarch64-linux-android24-clang;;
      armeabi-v7a) compiler=armv7a-linux-androideabi24-clang;;
    esac
    mkdir "$out/lib/$abi"
    elf="$out/lib/$abi/libhdr210_readiness.so"
    "$tc/$compiler" -std=c11 -O2 -Wall -Wextra -Werror -ffunction-sections -fdata-sections \
        -shared -fPIC -Wl,--gc-sections -Wl,-z,max-page-size=16384 "$root/native/readiness.c" \
        -landroid -ldl -o "$elf"
    "$tc/llvm-readelf" -h "$elf" | grep -E 'Class:|Machine:'
    if "$tc/llvm-readelf" -d "$elf" | grep -E 'NEEDED.*(libvulkan|libavcodec|libavformat|libavutil)'; then
        echo 'unexpected runtime dependency in clean-room readiness library' >&2
        exit 1
    fi
    for jni in nativeAbi nativeVulkan; do
        "$tc/llvm-nm" -D "$elf" | grep -F "Java_dev_hdr210_tvreadiness_ReadinessActivity_$jni"
    done
done
"$java/bin/javac" --release 8 -Xlint:all -Werror -cp "$platform" \
    -d "$out/compiled" "$root"/java/dev/hdr210/tvreadiness/*.java
mapfile -t classes < <(find "$out/compiled" -name '*.class' -type f | sort)
"$bt/d8" --min-api 24 --lib "$platform" --output "$out/classes" "${classes[@]}"
"$bt/aapt2" compile --dir "$root/res" -o "$out/resources.zip"
"$bt/aapt2" link -o "$out/base.apk" -I "$platform" --manifest "$root/AndroidManifest.xml" \
    --min-sdk-version 24 --target-sdk-version 35 --version-code 1 --version-name 0.1-tv-readiness "$out/resources.zip"
python3 - "$out" <<'PY'
from pathlib import Path
import sys,zipfile
d=Path(sys.argv[1])
with zipfile.ZipFile(d/"base.apk","a",compression=zipfile.ZIP_STORED) as z:
    z.write(d/"classes/classes.dex","classes.dex")
    for f in sorted((d/"lib").glob("*/libhdr210_readiness.so")):
        z.write(f,str(f.relative_to(d)))
PY
"$bt/zipalign" -P 16 -f 4 "$out/base.apk" "$out/aligned.apk"
"$java/bin/keytool" -genkeypair -keystore "$out/private-debug.jks" -storepass android \
    -keypass android -alias hdr210readiness -keyalg RSA -keysize 2048 -validity 180 \
    -dname 'CN=Local HDR210 Android TV Readiness' >/dev/null 2>&1
"$bt/apksigner" sign --ks "$out/private-debug.jks" --ks-pass pass:android --key-pass pass:android \
    --out "$out/HDR210-TV-Readiness-debug.apk" "$out/aligned.apk"
"$bt/apksigner" verify --verbose "$out/HDR210-TV-Readiness-debug.apk"
"$bt/aapt2" dump badging "$out/HDR210-TV-Readiness-debug.apk" | grep -E '^(package|sdkVersion|targetSdkVersion|native-code|launchable-activity|leanback)'
if "$bt/aapt2" dump permissions "$out/HDR210-TV-Readiness-debug.apk" | grep -q 'uses-permission'; then
    echo 'No APK permissions expected' >&2
    exit 1
fi
(cd "$out" && sha256sum HDR210-TV-Readiness-debug.apk lib/*/*.so) | tee "$out/SHA256SUMS"
wc -c "$out/HDR210-TV-Readiness-debug.apk"
