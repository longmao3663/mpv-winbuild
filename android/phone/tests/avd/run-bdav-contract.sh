#!/usr/bin/env bash
# Demux with optional AVC output buffer check. Use an existing test emulator and a pre-staged private sample there.
# No installation/signature or media transfer. Only simple filenames in the AVD temporary directory are accepted.
set -euo pipefail
umask 077
here=$(cd "$(dirname "$0")" && pwd)
phone=$(cd "$here/../.." && pwd)
serial=${1:-}
sample=${2:-}
hash=${3:-}
decode=${4:-}
[[ $serial =~ ^emulator-[0-9]+$ && $sample =~ ^/data/local/tmp/[A-Za-z0-9_.-]+\.m2ts$ &&
    $hash =~ ^[0-9a-f]{64}$ && ( -z $decode || $decode == --avc ) ]] || {
    echo "usage: $0 emulator-PORT /data/local/tmp/NAME.m2ts AC3_SHA256 [--avc]" >&2; exit 2
}
apk="$phone/build/outputs/apk/release/phone-release-unsigned.apk"
bt="${ANDROID_SDK_ROOT:?source the isolated toolchain}/build-tools/35.0.0"
sdk="$ANDROID_SDK_ROOT/platforms/android-35/android.jar"
classes="$phone/build/intermediates/javac/release/compileReleaseJavaWithJavac/classes"
cache="${GRADLE_USER_HOME:?source the isolated toolchain}/caches/modules-2/files-2.1"
a=(adb -s "$serial")
[[ "$("${a[@]}" shell getprop ro.kernel.qemu | tr -d '\r')" == 1 ]] || exit 3
[[ -f "$apk" && -d "$classes" ]] || { echo 'build :phone:assembleRelease first' >&2; exit 3; }
out=$(mktemp -d "${TMPDIR:-/tmp}/bdav-contract.XXXXXX")
remote=
cleanup() {
    if [[ $remote =~ ^/data/local/tmp/bdav-contract\.[A-Za-z0-9]+$ ]]; then
        "${a[@]}" shell rm -f "$remote/player.apk" "$remote/entry.jar" || :
        "${a[@]}" shell rmdir "$remote" || :
    fi
    rm -rf -- "$out"
}
trap cleanup EXIT
mkdir "$out"/{classes,dex}
for aar in "$cache"/androidx.media3/*/1.6.1/*/*.aar; do
    unzip -p "$aar" classes.jar >"$out/$(basename "$aar" .aar).jar"
done
cp="$classes:$out/*:$sdk"
for jar in "$cache"/{com.google.guava/guava/33.3.1-android,androidx.annotation/annotation-jvm/1.6.0,org.jetbrains.kotlin/kotlin-stdlib/2.1.0}/*/*.jar; do
    cp="$cp:$jar"
done
javac --release 8 -J-Xmx96m -encoding UTF-8 -cp "$cp" -d "$out/classes" "$here/BdavMediaContract.java"
jar cf "$out/entry-classes.jar" -C "$out/classes" .
"$bt/d8" -JXmx128m --min-api 33 --lib "$sdk" --output "$out/dex" "$out/entry-classes.jar"
jar cf "$out/entry.jar" -C "$out/dex" classes.dex
remote=$("${a[@]}" shell mktemp -d /data/local/tmp/bdav-contract.XXXXXX | tr -d '\r')
[[ $remote =~ ^/data/local/tmp/bdav-contract\.[A-Za-z0-9]+$ ]] || exit 4
"${a[@]}" push "$apk" "$remote/player.apk"
"${a[@]}" push "$out/entry.jar" "$remote/entry.jar"
"${a[@]}" shell chmod 444 "$remote/player.apk" "$remote/entry.jar"
"${a[@]}" shell "CLASSPATH=$remote/player.apk:$remote/entry.jar app_process /system/bin dev.hdr210.phone.BdavMediaContract $sample $hash $decode"
