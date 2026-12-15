#!/usr/bin/env bash
# Unused until explicitly approved and local asset rights cleared. No installs or transfers.
set -euo pipefail
umask 077
[[ $# == 7 ]] || {
  echo "usage: $0 ARM64_SO FIXTURE_DIR GRAPH_DIR WSI_DIR NEW_PRIVATE_OUTPUT OWNER_KEYSTORE OWNER_ALIAS" >&2
  exit 2
}
[[ "${HDR210_G7_OWNER_LOCAL:-}" == LOCAL_RIGHTS_AND_BUILD_CONFIRMED ]] || {
  echo "G7 owner-build not authorized. Stopping before files or credentials." >&2; exit 3;
}
root="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
native=$1; fixture=$2; graph=$3; wsi=$4; out=$(realpath -m "$5"); ks=$6; alias=$7
sdk="${ANDROID_SDK_ROOT:?use the pinned local SDK}"
bt="$sdk/build-tools/35.0.0"
platform="$sdk/platforms/android-35/android.jar"
readelf="$sdk/ndk/27.3.13750724/toolchains/llvm/prebuilt/linux-x86_64/bin/llvm-readelf"
[[ -f "$ks" && -n "$alias" ]]
"$readelf" -h "$native" | grep -Fq AArch64
"$readelf" -d "$native" | grep -Fq '[libvulkan.so]'
! "$readelf" -d "$native" | grep -Eiq 'libavcodec|libavformat|libavutil'
mkdir "$out"
mkdir "$out/classes" "$out/dex"
python3 "$root/owner-inputs.py" enable "$native" "$fixture" "$graph" "$wsi" "$out/BundlePins.java"
mapfile -t java_files < <(find "$root/java" -name '*.java' -type f | LC_ALL=C sort)
"${JAVA_HOME:?}/bin/javac" --release 8 -encoding UTF-8 -Xlint:all -Werror -cp "$platform" -d "$out/classes" \
    "$out/BundlePins.java" "${java_files[@]}"
mapfile -t classes < <(find "$out/classes" -name '*.class' -type f | LC_ALL=C sort)
"$bt/d8" --min-api 33 --lib "$platform" --output "$out/dex" "${classes[@]}"
"$bt/aapt2" link -I "$platform" --manifest "$root/AndroidManifest.xml" -o "$out/base.apk" \
   --min-sdk-version 33 --target-sdk-version 35 --version-code 1 --version-name 0.1-g7-owner-local
python3 "$root/owner-inputs.py" pack "$native" "$fixture" "$graph" "$wsi" "$out/base.apk" "$out/dex/classes.dex"
"$bt/zipalign" -P 16 -f 4 "$out/base.apk" "$out/aligned.apk"
pass=()
[[ ! -v HDR210_OWNER_KS_PASS ]] || pass+=(--ks-pass env:HDR210_OWNER_KS_PASS)
[[ ! -v HDR210_OWNER_KEY_PASS ]] || pass+=(--key-pass env:HDR210_OWNER_KEY_PASS)
# v1 adds META-INF entry files that would violate the exact archive allowlist.
"$bt/apksigner" sign --v1-signing-enabled false --v2-signing-enabled true \
    --v3-signing-enabled true --v4-signing-enabled false --ks "$ks" --ks-key-alias "$alias" "${pass[@]}" \
    --out "$out/g7-owner-local.apk" "$out/aligned.apk"
"$bt/apksigner" verify --verbose "$out/g7-owner-local.apk"
python3 "$root/owner-inputs.py" audit "$out/g7-owner-local.apk"
permissions="$("$bt/aapt" dump permissions "$out/g7-owner-local.apk")"
! grep -Fq uses-permission <<<"$permissions"
sha256sum "$out/g7-owner-local.apk"
