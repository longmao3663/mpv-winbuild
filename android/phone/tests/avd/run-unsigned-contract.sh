#!/usr/bin/env bash
# A dedicated already-running test emulator only. No install or signature.
set -euo pipefail
umask 077
here=$(cd "$(dirname "$0")" && pwd)
phone=$(cd "$here/../.." && pwd)
serial=${1:-}
[[ $serial =~ ^emulator-[0-9]+$ ]] || { echo "usage: $0 emulator-SERIAL" >&2; exit 2; }
apk="$phone/build/outputs/apk/release/phone-release-unsigned.apk"
bt="${ANDROID_SDK_ROOT:?source the isolated toolchain}/build-tools/35.0.0"
sdk="$ANDROID_SDK_ROOT/platforms/android-35/android.jar"
a=(adb -s "$serial")
[[ "$("${a[@]}" shell getprop ro.kernel.qemu | tr -d '\r')" == 1 ]] || exit 3
[[ "$("${a[@]}" shell getprop sys.boot_completed | tr -d '\r')" == 1 ]] || exit 3
out=$(mktemp -d "${TMPDIR:-/tmp}/dual-avd-contract.XXXXXX")
mkdir "$out/classes" "$out/dex"
app="$phone/src/main/java/dev/hdr210/preview"
javac --release 8 -encoding UTF-8 -cp "$sdk" -d "$out/classes" "$here/AndroidOutputContract.java" \
    "$app/PreviewOutput.java" "$app/NativePreview.java" "$app/NativeHdrPreview.java"
# Only place the test entry in this DEX. App classes must resolve from the actual archive.
mkdir -p "$out/entry/dev/hdr210/preview"
cp "$out/classes/dev/hdr210/preview/AndroidOutputContract.class" "$out/entry/dev/hdr210/preview/"
jar cf "$out/classes.jar" -C "$out/entry" .
"$bt/d8" --min-api 33 --lib "$sdk" --output "$out/dex" "$out/classes.jar"
jar cf "$out/contract.jar" -C "$out/dex" classes.dex
remote=$("${a[@]}" shell mktemp -d /data/local/tmp/hdr210-contract.XXXXXX | tr -d '\r')
[[ $remote =~ ^/data/local/tmp/hdr210-contract\.[A-Za-z0-9]+$ ]] || exit 4
cleanup() { "${a[@]}" shell rm -f "$remote/player.apk" "$remote/contract.jar"; "${a[@]}" shell rmdir "$remote"; }
trap cleanup EXIT
"${a[@]}" push "$apk" "$remote/player.apk"
"${a[@]}" push "$out/contract.jar" "$remote/contract.jar"
"${a[@]}" shell chmod 444 "$remote/player.apk" "$remote/contract.jar"
"${a[@]}" shell "CLASSPATH=$remote/player.apk:$remote/contract.jar app_process /system/bin dev.hdr210.preview.AndroidOutputContract"
