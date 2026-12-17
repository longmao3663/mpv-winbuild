#!/usr/bin/env bash
# Probe a caller-selected Android emulator and leave its app UI untouched.
set -euo pipefail
if (($# != 3)); then
    echo "Usage: source toolchain/env.sh; $0 emulator-PORT FFmpeg-build-dir Media3-and-Guava-jar-dir" >&2
    exit 2
fi
SER=$1
[[ "$SER" =~ ^emulator-[0-9]+$ ]]
FFMPEG=$(realpath "$2")
DEPS=$(realpath "$3")
[[ "$(adb -s "$SER" get-state)" == device ]]
[[ "$(adb -s "$SER" shell getprop ro.product.cpu.abi | tr -d '\r')" == x86_64 ]]
grep -Fx 'ABI x86_64' "$FFMPEG/metadata/source-versions.txt" >/dev/null
HERE=$(cd "$(dirname "$0")" && pwd)
DIR=$(mktemp -d "${TMPDIR:-/tmp}/hdr210-ac3-probe.XXXXXX")
APK="$DIR/probe.jar"
mkdir -p "$DIR/classes"
shopt -s nullglob
jars=("$DEPS"/*.jar)
[[ "${#jars[@]}" -gt 0 ]]
CLASSPATH=$(IFS=:; echo "${jars[*]}")
"$JAVA_HOME/bin/javac" --release 17 \
    -cp "$ANDROID_HOME/platforms/android-35/android.jar:$CLASSPATH" \
    -d "$DIR/classes" "$HERE"/PlatformAc3Probe.java "$HERE"/FfmpegAc3Probe.java \
    "$FFMPEG"/metadata/*.java
(cd "$DIR/classes"; "$JAVA_HOME/bin/jar" cf "$DIR/classes.jar" .)
"$ANDROID_HOME"/build-tools/35.0.0/d8 -JXmx512m --min-api 26 \
    --lib "$ANDROID_HOME/platforms/android-35/android.jar" \
    --output "$APK" "$DIR/classes.jar" "${jars[@]}"
# Generated multichannel test signal. No film data is part of the fixture.
ffmpeg -v error -f lavfi -i 'aevalsrc=0.2*sin(2*PI*220*t)|0.2*sin(2*PI*330*t)|0.2*sin(2*PI*440*t)|0.2*sin(2*PI*100*t)|0.2*sin(2*PI*550*t)|0.2*sin(2*PI*660*t):channel_layout=5.1(side):s=48000' \
    -t 2 -c:a ac3 -b:a 384k "$DIR/tone51.ac3"
DST="/data/local/tmp/$(basename "$DIR")"
adb -s "$SER" shell mkdir "$DST"
adb -s "$SER" push "$APK" "$DIR/tone51.ac3" "$FFMPEG"/runtime/lib*.so "$DST/"
timeout 30 adb -s "$SER" shell "chmod 0444 $DST/probe.jar; CLASSPATH=$DST/probe.jar app_process /system/bin PlatformAc3Probe $DST/tone51.ac3" \
    | tee "$DIR/platform.txt"
timeout 30 adb -s "$SER" shell "LD_LIBRARY_PATH=$DST CLASSPATH=$DST/probe.jar app_process -Djava.library.path=$DST /system/bin androidx.media3.decoder.ffmpeg.FfmpegAc3Probe $DST/tone51.ac3" \
    | tee "$DIR/extension.txt"
printf 'Probe logs: %s\n' "$DIR"
