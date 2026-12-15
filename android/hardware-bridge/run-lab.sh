#!/usr/bin/env bash
# Private isolated x86 AVD only; never operate a physical device.
set -euo pipefail
umask 077
[[ $# == 7 && "$1" =~ ^emulator-[0-9]+$ ]] || {
  echo "usage: $0 emulator-SERIAL PRIVATE_APK FIXTURE_DIR PROFILE_DIR WINDOW_DIR DISPLAY_JSON NEW_EVIDENCE_DIR" >&2
  exit 2
}
serial=$1; apk=$2; fixtures=$3; profiles=$4; window=$5; display=$6; evidence=$7
root="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ad=("${ADB:-adb}" -s "$serial")
pkg=dev.hdr210.hardwarebridge
[[ "$(timeout 8 "${ad[@]}" shell getprop ro.kernel.qemu | tr -d '\r')" == 1 ]]
[[ "$(timeout 8 "${ad[@]}" shell getprop ro.product.cpu.abi | tr -d '\r')" == x86_64 ]]
[[ "$(timeout 8 "${ad[@]}" shell getprop sys.boot_completed | tr -d '\r')" == 1 ]]
mkdir "$evidence"
timeout 80 "${ad[@]}" install --no-streaming -r "$apk" | tee "$evidence/install.txt"
grep -xq Success "$evidence/install.txt"
timeout 10 "${ad[@]}" shell "run-as $pkg mkdir -p files/assets"
sha256sum "$apk" >"$evidence/private-apk.sha256"

push_asset() {
  local filename=$1 src=$2 actual expected
  [[ "$filename" =~ ^[a-zA-Z0-9._-]+$ && -s "$src" ]]
  timeout 15 "${ad[@]}" shell -T "run-as $pkg sh -c 'cat > files/assets/$filename'" <"$src"
  actual="$(timeout 15 "${ad[@]}" exec-out run-as "$pkg" cat "files/assets/$filename" | sha256sum | cut -d' ' -f1)"
  expected="$(sha256sum "$src" | cut -d' ' -f1)"
  [[ "$actual" == "$expected" ]]
  printf '%s  %s\n' "$actual" "$filename" >>"$evidence/staged-inputs.sha256"
}

run_mode() {
  local mode=$1 pid
  timeout 10 "${ad[@]}" shell am force-stop "$pkg"
  timeout 45 "${ad[@]}" shell am start -W -n "$pkg/.ProbeActivity" --es mode "$mode" | tee "$evidence/$mode-launch.txt"
  grep -xq 'Status: ok' "$evidence/$mode-launch.txt"
  for _ in {1..80}; do
    pid="$(timeout 10 "${ad[@]}" shell pidof "$pkg" | tr -d '\r')"
    [[ "$pid" =~ ^[0-9]+$ ]]
    timeout 10 "${ad[@]}" logcat -d --pid="$pid" -s HDR210G6Java:I HDR210Linked:I >"$evidence/$mode.log"
    grep -q "G6_RESULT mode=$mode " "$evidence/$mode.log" && break
    sleep 0.5
  done
  grep "G6_RESULT mode=$mode " "$evidence/$mode.log"
}

push_asset main10-1920x640.mp4 "$fixtures/main10-1920x640.mp4"
push_asset p010-oracle.json "$fixtures/p010-oracle.json"
push_asset display-reference.json "$display"
run_mode vendor
python3 "$root/verify.py" vendor "$evidence/vendor.log" "$display"
# Disjoint, explicit synthetic mode. The real MediaCodec path could not
# consume synthetic P010 or execute HDR210 during its negative test.
push_asset oracle.p010 "$fixtures/oracle.p010"
for shader in CHROMA_NATIVE_V MEASURE_TV2 MODE1_TONE MOTION_0BE64F579605CBE2 MOTION_30A6BEE4B57F965E \
  MOTION_82A9ADBD8EFD6BBC MOTION_89B3B2A9264CEEC7 MOTION_91943383E5A1FCB5 \
  MOTION_B0D173BA74939467 MOTION_BC3DC2FA99B9AC79 MOTION_E393BA1B72D61001 P010_TO_NATIVE_RGB \
  PRESENT_RECOVERED REFERENCE_VERTEX RESIZE_16_H RESIZE_16_V RESIZE_4_V RESIZE_8_H; do
  push_asset "$shader.spv" "$profiles/$shader.spv"
done
for data in hdr_configuration.bin pq_decode.bin pq_encode.bin renderer.settings worker.settings; do
  push_asset "$data" "$profiles/$data"
done
for shader in LINKED_WINDOW_FRAG LINKED_WINDOW_VERT; do
  push_asset "$shader.spv" "$window/$shader.spv"
done
run_mode synthetic
python3 "$root/verify.py" synthetic "$evidence/synthetic.log" "$display"
