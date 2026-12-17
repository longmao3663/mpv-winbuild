#!/usr/bin/env bash
# Build the optional AC-3-only runtime libraries beside, not inside, the app.
set -euo pipefail
if (($# != 4)); then
    echo "Usage: $0 FFmpeg-source Android-NDK {x86_64|arm64-v8a} NEW-output-dir" >&2
    exit 2
fi
SRC=$(realpath "$1")
TC=$(realpath "$2")/toolchains/llvm/prebuilt/linux-x86_64/bin
ABI=$3
OUT=$(realpath -m "$4")
PIN=74e4393595cf2b5857f0da925c4e0dd74ea306e5
MEDIA3=839c4a90f2ab36e48be73e1b5e907f3283dce72e
BASE=https://raw.githubusercontent.com/androidx/media/$MEDIA3/libraries/decoder_ffmpeg/src/main
[[ "$(git -C "$SRC" rev-parse HEAD)" == "$PIN" ]]
[[ -z "$(git -C "$SRC" status --porcelain)" ]]
case "$ABI" in
    x86_64)   arch=x86_64; target=x86_64-linux-android26; asm=(--disable-x86asm) ;;
    arm64-v8a) arch=aarch64; target=aarch64-linux-android26; asm=() ;;
    *) exit 2 ;;
esac
[[ ! -e "$OUT" ]]
mkdir -p "$OUT"/{metadata,object,runtime}
if (( $(df -Pm "$OUT" | awk 'NR==2 {print $4}') < 3072 )); then
    echo "Need 3 GiB free disk to proceed." >&2
    exit 1
fi
if (( $(awk '/^MemAvailable:/ {print int($2/1024)}' /proc/meminfo) < 1600 )); then
    echo "Need 1.6 GiB available RAM to proceed." >&2
    exit 1
fi
META="$OUT/metadata"
BUILD="$OUT/object"
RUNTIME="$OUT/runtime"
INSTALL="$OUT/install"
[[ -x "$TC/$target-clang" ]]
export PATH="$TC:$PATH"
cd "$BUILD"
# FFmpeg embeds the configure command in its public *_configuration() strings.
# Keep host usernames/workspace locations out of those strings.
"$SRC/configure" \
    --prefix=/usr --libdir=/usr/lib --target-os=android \
    --arch="$arch" --enable-cross-compile \
    --cc="$target-clang" --cxx="$target-clang++" \
    --ar=llvm-ar --nm=llvm-nm --ranlib=llvm-ranlib \
    --strip=llvm-strip --enable-shared --disable-static \
    --build-suffix=_hdr210_ac3 --disable-symver --enable-pic \
    --extra-ldflags="-Wl,-z,max-page-size=16384,-z,common-page-size=16384" \
    --disable-doc --disable-programs --disable-network --disable-debug \
    --disable-autodetect --disable-everything --disable-avdevice \
    --disable-avformat --disable-avfilter --disable-swscale --disable-vulkan \
    --disable-gpl --disable-version3 --disable-nonfree --enable-small \
    --enable-swresample --enable-decoder=ac3 "${asm[@]}"
cp config.h config_components.h ffbuild/config.mak "$META/"
grep -Fx '#define CONFIG_AC3_DECODER 1' config_components.h
awk '$1=="#define" && $2 ~ /_DECODER$/ && $3 == 1 {print $2}' config_components.h | grep -Fx CONFIG_AC3_DECODER
test "$(awk '$1=="#define" && $2 ~ /_DECODER$/ && $3 == 1 {print $2}' config_components.h | wc -l)" = 1
grep -E '^#define CONFIG_(GPL|NONFREE|VERSION3) 0$' config.h
nice -n 12 make -j1
make -j1 install-libs DESTDIR="$INSTALL"
for lib in avcodec avutil swresample; do
    cp "$INSTALL/usr/lib/lib${lib}_hdr210_ac3.so" "$RUNTIME/"
done
find "$RUNTIME" -maxdepth 1 -type f -name 'lib*.so' -printf '%f\n'
for item in FfmpegAudioRenderer FfmpegAudioDecoder FfmpegDecoderException FfmpegLibrary; do
    curl --fail --silent --show-error --location --max-time 30 \
        "$BASE/java/androidx/media3/decoder/ffmpeg/$item.java" -o "$META/$item.java"
done
curl --fail --silent --show-error --location --max-time 30 \
    "$BASE/jni/ffmpeg_jni.cc" -o "$META/ffmpeg_jni.cc"
"$TC/$target-clang++" -std=c++17 -O2 -fPIC -shared -static-libstdc++ \
    -Wl,-z,max-page-size=16384,-z,common-page-size=16384,-z,defs \
    -Wl,-soname,libffmpegJNI.so \
    -I "$SRC" -I "$BUILD" "$META/ffmpeg_jni.cc" \
    -L "$RUNTIME" -lavcodec_hdr210_ac3 -lswresample_hdr210_ac3 -lavutil_hdr210_ac3 \
    -llog -o "$RUNTIME/libffmpegJNI.so"
for so in "$RUNTIME"/lib*.so; do
    if LC_ALL=C strings -a "$so" | grep -E '/(home|Users)/' >/dev/null; then
        echo "Host user path was embedded in $(basename "$so")" >&2
        exit 1
    fi
    for path in "$SRC" "$OUT" "$TC"; do
        if LC_ALL=C strings -a "$so" | grep -F "$path" >/dev/null; then
            echo "Host build path was embedded in $(basename "$so")" >&2
            exit 1
        fi
    done
    "$TC/llvm-readelf" -W -h -l -d "$so"
    "$TC/llvm-readelf" -W -l "$so" | awk '$1=="LOAD" {n++; if ($NF!="0x4000") bad=1} END {exit (!n||bad)}'
done > "$META/elf.txt"
cp "$SRC"/COPYING.LGPLv2.1 "$META/FFmpeg-LICENSE.txt"
curl --fail --silent --show-error --location --max-time 30 \
    "https://raw.githubusercontent.com/androidx/media/$MEDIA3/LICENSE" \
    -o "$META/Media3-LICENSE.txt"
printf 'FFmpeg %s\nMedia3 %s\nABI %s\nNDK %s\n' "$PIN" "$MEDIA3" "$ABI" "$("$TC/$target-clang" --version | head -1)" > "$META/source-versions.txt"
(cd "$RUNTIME"; sha256sum lib*.so) > "$META/runtime.sha256"
(cd "$META"; sha256sum *.java ffmpeg_jni.cc) > "$META/extension-sources.sha256"
du -sh "$OUT"
