#!/usr/bin/env bash
set -euo pipefail
if [[ $# != 3 || ! "$1" =~ ^emulator-[0-9]+$ ]]; then
  echo "usage: $0 emulator-SERIAL probe-debug.apk empty-evidence-dir" >&2; exit 2
fi
serial=$1
apk=$2
dest=$3
adb_cmd=("${ADB:-adb}" -s "$serial")
component='dev.hdr210.tvt2/.ProbeActivity'
package='dev.hdr210.tvt2'
test -s "$apk"
test "$(timeout 10 "${adb_cmd[@]}" shell getprop ro.kernel.qemu | tr -d '\r')" = 1
test "$(timeout 10 "${adb_cmd[@]}" shell getprop sys.boot_completed | tr -d '\r')" = 1
mkdir -p "$dest"
test -z "$(find "$dest" -mindepth 1 -maxdepth 1 -print -quit)"
sha256sum "$apk" > "$dest/apk.sha256"
timeout 80 "${adb_cmd[@]}" install --no-streaming -r "$apk" | tee "$dest/install.txt"
grep -xq 'Success' "$dest/install.txt"
for mode in surface-sdr direct-p010; do
  timeout 10 "${adb_cmd[@]}" shell am force-stop "$package"
  timeout 50 "${adb_cmd[@]}" shell am start -W -n "$component" --es mode "$mode" | tee "$dest/$mode-launch.txt"
  grep -xq 'Status: ok' "$dest/$mode-launch.txt"
  for _ in {1..50}; do
    pid="$(timeout 10 "${adb_cmd[@]}" shell pidof "$package" | tr -d '\r')"
    test -n "$pid"
    timeout 10 "${adb_cmd[@]}" logcat -d --pid="$pid" -s T2DecodeProbe:I > "$dest/$mode.log"
    grep -q "T2_RESULT mode=$mode " "$dest/$mode.log" && break
    sleep 0.5
  done
  grep "T2_RESULT mode=$mode " "$dest/$mode.log"
done
grep -Eq 'T2_RESULT mode=surface-sdr status=SURFACE_PASS .*decoded=48 .*eos=true cleanup=ok' "$dest/surface-sdr.log"
grep -Eq 'T2_SURFACE_FRAME mode=surface-sdr number=3 pts_us=[0-9]+' "$dest/surface-sdr.log"
# Expected specifically for the lab's AVD without vendor Main10 P010 output.
# If a different AVD really advertises and passes P010, record that separately.
grep -Eq 'T2_RESULT mode=direct-p010 status=NO_CANDIDATE .*checked=0 .*cleanup=ok' "$dest/direct-p010.log"
echo "PASS: SDR codec/Surface smoke and explicit no-P010-candidate rejection; no real device or HDR proof"
