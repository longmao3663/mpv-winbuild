#!/usr/bin/env bash
# Private source+host+NDK qualification only. No installation, emulator, APK or signing.
set -euo pipefail
umask 077
[[ $# == 7 ]] || {
    echo "usage: $0 G8_REPO MAPPER_REPO MAPPER_EVIDENCE SOFTFLOAT NDK VULKAN_INCLUDE NEW_OUT" >&2
    exit 2
}
here=$(cd -- "$(dirname -- "$0")" && pwd)
producer=$(realpath "$1"); mapper=$(realpath "$2"); proof=$(realpath "$3")
soft=$(realpath "$4"); ndk=$(realpath "$5"); vki=$(realpath "$6"); out=$7
# Check the exact private synthetic fixture and independent stock result, not a convenient replacement.
sha() { printf '%s  %s\n' "$1" "$2" | sha256sum -c --status; }
sha 0de13b82ada60a00124e231daf6d2bcce3e16a3d7bc2a1db84c969712572950b "$proof/mixed.p010"
sha a92295013a24f9e6ac258c70146bb772035dd5c349eb9597a4056243d23dd9e1 "$proof/timing.tsv"
sha bed2e3b0cdaf074a041eb049aa93d54244e2500d8ea72eb83171cb304fa1fcc7 "$proof/mixed/stock.rgba16f"
sha 66f921318c72dbd5481485e97ac1a523c340524c061e288156d295301254ed3b "$proof/mixed/projected.lut"
mkdir -- "$out"; out=$(realpath "$out")
p="$out/src"
python3 -B "$here/project-g8.py" "$producer" "$mapper" "$p"
shader="$ndk/shader-tools/linux-x86_64"
bin="$ndk/toolchains/llvm/prebuilt/linux-x86_64/bin"
cp -r -- "$proof/assets" "$out/assets"
assets="$out/assets"
test ! -e "$assets/PQ_WSI_VERT.spv" && test ! -e "$assets/PQ_WSI_FRAG.spv"
"$shader/glslc" --target-env=vulkan1.0 -Werror -O "$here/pq.vert" -o "$assets/PQ_WSI_VERT.spv"
"$shader/glslc" --target-env=vulkan1.0 -Werror -O "$here/pq.frag" -o "$assets/PQ_WSI_FRAG.spv"
"$shader/spirv-val" --target-env vulkan1.0 "$assets/PQ_WSI_VERT.spv"
"$shader/spirv-val" --target-env vulkan1.0 "$assets/PQ_WSI_FRAG.spv"
sha afd1d25e59963c5cf80f12eb849f393afc00771093293e6e1ca0aa87860cce98 "$assets/PQ_WSI_VERT.spv"
sha 23b453712779b24f692c69248ec488eae8b0745c09c53113b35093ba44347c0e "$assets/PQ_WSI_FRAG.spv"
mkdir "$out/java"
sdk="${ANDROID_SDK_ROOT:?source isolated toolchain first}/platforms/android-35/android.jar"
shim="$p/tools/android-pq-output"
javac --release 8 -Xlint:all -Werror -encoding UTF-8 -cp "$sdk" -d "$out/java" -h "$shim" "$shim/NativeHdrPreview.java"
join="$p/tools/android-render/build-linked.sh"
for abi in arm64-v8a x86_64; do
    "$join" --hdr-wsi "$abi" "$soft" "$out/$abi" "$ndk"
    so="$out/$abi/$abi/libhdr210_hdrpreview.so"
    "$bin/llvm-nm" -D --defined-only "$so" | awk '{print $3}' | LC_ALL=C sort >"$out/$abi.exports"
    diff -u <(printf 'Java_dev_hdr210_preview_NativeHdrPreview_native%s\n' Commit Finish OutputDiagnostic Stage Start Stop) "$out/$abi.exports"
    "$bin/llvm-readelf" -hldW "$so" > "$out/$abi.elf"
    grep -F 'libnativewindow.so' "$out/$abi.elf" >/dev/null
    ! grep -Ei 'NEEDED.*(libavcodec|libavformat|libavutil|libcrypto)' "$out/$abi.elf"
    awk '$1=="LOAD" {++n;if($NF!="0x4000") a=1} END {exit !n||a}' "$out/$abi.elf"
    echo "$abi Android source + JNI link PASS (not device execution)"
done
cc -std=c11 -g -Wall -Wextra -Werror -I"$here" -I"$vki" -fsanitize=undefined -fno-sanitize-recover=all \
    "$here/tests/contracts.c" "$here/pq_output.c" -l:libvulkan.so.1 -lm -o "$out/contract"
"$out/contract"
"$join" --hdr-proof-host "$soft" "$out/host" "$ndk" "$vki"
unset HDR210_RENDER_DEVICE LD_PRELOAD
lock=${HDR210_LAB_GPU_LOCK:-/tmp/mpv-hdr210-perf.lock}
for m in full preview; do
    d="$out/$m"
    mkdir "$d"
    flock -w 90 "$lock" timeout 40 "$out/host/preview-hdr-linear-linux" "$assets" "$proof/timing.tsv" \
        "$d/run.tsv" "$d/linear.bin" "$d/lut.bin" "$d/r-low.bin" "$d/b-low.bin" "$m" \
        < "$proof/mixed.p010" | tee "$d/window.log"
    cmp "$d/run.tsv" "$proof/mixed/projected.tsv"
    python3 -B "$here/verify-g8.py" "$d" "$m" "$proof/mixed/stock.rgba16f" "$proof/mixed/projected.lut"
done
