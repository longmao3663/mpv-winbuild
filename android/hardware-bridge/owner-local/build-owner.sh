#!/usr/bin/env bash
# Self-build on the owner's authorized workstation; never distributes.
set -euo pipefail
umask 077
root="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
shared="$root/../java/dev/hdr210/hardwarebridge"
mode=${1:-}
if [[ "$mode" == --plan && $# == 7 ]]; then :
elif [[ "$mode" == --build && $# == 9 ]]; then
  [[ "${HDR210_LOCAL_OWNER:-}" == LOCAL_RIGHTS_CONFIRMED ]] || {
    echo "Blocked: do not build unless the owner has cleared local provenance and rights" >&2
    exit 3
  }
else
  echo "usage: $0 --plan|--build ARM64_SO FIXTURE_DIR PROFILE_DIR WINDOW_DIR DISPLAY_JSON NEW_OUTPUT [OWNER_KEYSTORE OWNER_KEY_ALIAS]" >&2
  exit 2
fi
native=$2; fixture=$3; profile=$4; window=$5; display=$6; out=$(realpath -m "$7")
sdk="${ANDROID_SDK_ROOT:?path to local Android SDK}"
bt="$sdk/build-tools/35.0.0"
platform="$sdk/platforms/android-35/android.jar"
readelf="$sdk/ndk/27.3.13750724/toolchains/llvm/prebuilt/linux-x86_64/bin/llvm-readelf"
"$readelf" -h "$native" | grep -q 'AArch64'
"$readelf" -d "$native" | grep -q '\[libvulkan.so\]'
if "$readelf" -d "$native" | grep -Eiq 'libavcodec|libavformat|libavutil'; then exit 4; fi
mkdir "$out"
mkdir "$out/classes" "$out/dex"
python3 "$root/bundle.py" plan "$native" "$fixture" "$profile" "$window" "$display" "$out/OwnerPins.java"
mapfile -t classes < <(find "$root/java" -type f -name '*.java' | LC_ALL=C sort)
"${JAVA_HOME:?}/bin/javac" --release 8 -Xlint:all -Werror -cp "$platform" -d "$out/classes" \
  "$out/OwnerPins.java" "${classes[@]}" "$shared"/{Failure,NativeBridge,Runner,Witness}.java
mapfile -t bytecode < <(find "$out/classes" -type f -name '*.class' | LC_ALL=C sort)
"$bt/d8" --min-api 33 --lib "$platform" --output "$out/dex" "${bytecode[@]}"
if [[ "$mode" == --plan ]]; then
  test -s "$out/dex/classes.dex"
  echo "Owner launcher Java/D8 passed. No APK, key, copied asset or device action."
  exit 0
fi
ks=$(realpath "$8")
alias=$9
[[ -f "$ks" && -n "$alias" ]]
"$bt/aapt2" link -I "$platform" --manifest "$root/AndroidManifest.xml" -o "$out/base.apk" \
  --min-sdk-version 33 --target-sdk-version 35 --version-code 1 --version-name 0.1-g6-owner-local
python3 "$root/bundle.py" pack "$native" "$fixture" "$profile" "$window" "$display" "$out/base.apk" "$out/dex/classes.dex"
"$bt/zipalign" -P 16 -f 4 "$out/base.apk" "$out/aligned.apk"
pass=()
[[ ! -v HDR210_OWNER_KS_PASS ]] || pass+=(--ks-pass env:HDR210_OWNER_KS_PASS)
[[ ! -v HDR210_OWNER_KEY_PASS ]] || pass+=(--key-pass env:HDR210_OWNER_KEY_PASS)
"$bt/apksigner" sign --ks "$ks" --ks-key-alias "$alias" "${pass[@]}" \
  --out "$out/g6-owner-local.apk" "$out/aligned.apk"
"$bt/apksigner" verify --verbose "$out/g6-owner-local.apk"
python3 "$root/bundle.py" audit "$out/g6-owner-local.apk"
permissions="$("$bt/aapt" dump permissions "$out/g6-owner-local.apk")"
! grep -Fq 'uses-permission' <<<"$permissions"
"$bt/aapt" dump badging "$out/g6-owner-local.apk" | grep -F "launchable-activity: name='dev.hdr210.hardwarebridge.OwnerActivity'"
sha256sum "$out/g6-owner-local.apk"
echo "Local owner artifact only. Never upload or distribute."
