#!/usr/bin/env bash
# Shell ART probe against a dedicated read-only x86_64 AVD; no APK install or signing.
set -euo pipefail
umask 077
[[ $# == 2 && $1 =~ ^emulator-[0-9]+$ ]] || {
    echo "usage: $0 emulator-SERIAL LOCAL_X86_64_PQ_JNI_SO" >&2; exit 2
}
a=(adb -s "$1")
native=$(realpath "$2")
[[ "$("${a[@]}" shell getprop ro.kernel.qemu | tr -d '\r')" == 1 ]] || exit 3
[[ "$("${a[@]}" shell getprop sys.boot_completed | tr -d '\r')" == 1 ]] || exit 3
[[ "$("${a[@]}" shell getprop ro.product.cpu.abi | tr -d '\r')" == x86_64 ]] || exit 3
here=$(cd "$(dirname "$0")/.." && pwd)
sdk="${ANDROID_SDK_ROOT:?source isolated environment first}"
ndk="$sdk/ndk/27.3.13750724/toolchains/llvm/prebuilt/linux-x86_64/bin"
bt="$sdk/build-tools/35.0.0"
out=$(mktemp -d "${TMPDIR:-/tmp}/android-pq-query.XXXXXX")
mkdir "$out/classes" "$out/dex"
javac --release 8 -cp "$sdk/platforms/android-35/android.jar" -d "$out/classes" \
    "$here/tests/AvdPqWindow.java" "$here/g8/NativeHdrPreview.java"
jar cf "$out/classes.jar" -C "$out/classes" .
"$bt/d8" --min-api 29 --output "$out/dex" "$out/classes.jar"
jar cf "$out/caps.jar" -C "$out/dex" classes.dex
"$ndk/x86_64-linux-android29-clang" -std=c11 -O2 -Wall -Wextra -Werror -I"$here" -fPIC -shared -Wl,-z,defs \
    "$here/tests/avd-caps.c" "$here/pq_output.c" -landroid -lnativewindow -lvulkan -lm -o "$out/caps.so"
remote=$("${a[@]}" shell mktemp -d /data/local/tmp/hdr210-pq-caps.XXXXXX | tr -d '\r')
[[ $remote =~ ^/data/local/tmp/hdr210-pq-caps\.[A-Za-z0-9]+$ ]] || exit 4
cleanup() { "${a[@]}" shell rm -f "$remote/caps.jar" "$remote/caps.so" "$remote/pq.so"; "${a[@]}" shell rmdir "$remote"; }
trap cleanup EXIT
"${a[@]}" push "$out/caps.jar" "$remote/caps.jar"
"${a[@]}" push "$out/caps.so" "$remote/caps.so"
"${a[@]}" push "$native" "$remote/pq.so"
"${a[@]}" shell chmod 444 "$remote/caps.jar" "$remote/caps.so" "$remote/pq.so"
timeout 30 "${a[@]}" shell "CLASSPATH=$remote/caps.jar app_process /system/bin dev.hdr210.preview.AvdPqWindow $remote/caps.so $remote/pq.so"
