#!/usr/bin/env bash
set -euo pipefail
if [[ $# != 4 || ! "$1" =~ ^emulator-[0-9]+$ || ! "$2" =~ ^(mobile|tv)$ ]]; then
  echo "Usage: $0 emulator-SERIAL mobile|tv path/to.apk empty-evidence-directory" >&2
  exit 2
fi
serial=$1
flavor=$2
apk=$3
out=$4
adb_bin="${ADB:-adb}"
adb_cmd=("$adb_bin" -s "$serial")
package="dev.hdr210.probe.$flavor"
component="$package/dev.hdr210.probe.PlaybackActivity"

test -f "$apk"
test "$("${adb_cmd[@]}" shell getprop ro.kernel.qemu | tr -d '\r')" = 1
test "$("${adb_cmd[@]}" shell getprop sys.boot_completed | tr -d '\r')" = 1
mkdir -p "$out"
if [[ -n "$(find "$out" -mindepth 1 -maxdepth 1 -print -quit)" ]]; then
  echo "Evidence directory must be empty; choose a fresh directory." >&2
  exit 1
fi
"${adb_cmd[@]}" shell pm list features > "$out/features.txt"
category=android.intent.category.LAUNCHER
if [[ "$flavor" == tv ]]; then
  grep -Fq 'feature:android.software.leanback' "$out/features.txt"
  category=android.intent.category.LEANBACK_LAUNCHER
elif grep -Fq 'feature:android.software.leanback' "$out/features.txt"; then
  echo "Mobile smoke needs a non-TV emulator." >&2
  exit 1
else
  rotation_before="$("${adb_cmd[@]}" shell wm user-rotation | tr -d '\r')"
  if [[ ! "$rotation_before" =~ ^(free|lock\ [0-3])$ ]]; then
    echo "Cannot identify previous mobile AVD rotation: $rotation_before" >&2
    exit 1
  fi
  restore_rotation() {
    if [[ "$rotation_before" == free ]]; then
      "${adb_cmd[@]}" shell wm user-rotation free >/dev/null || true
    else
      "${adb_cmd[@]}" shell wm user-rotation lock "${rotation_before#lock }" >/dev/null || true
    fi
  }
  trap restore_rotation EXIT
  "${adb_cmd[@]}" shell wm user-rotation lock 0
fi

"${adb_cmd[@]}" install -r "$apk" | tee "$out/install.txt"
grep -qx Success "$out/install.txt"
"${adb_cmd[@]}" shell cmd package resolve-activity --brief \
  -a android.intent.action.MAIN -c "$category" -p "$package" > "$out/launcher.txt"
resolved="$(tr -d '\r' < "$out/launcher.txt" | grep -Fx "$component")"
test "$resolved" = "$component"
"${adb_cmd[@]}" shell am force-stop "$package"
if [[ "$flavor" == tv ]]; then
  "${adb_cmd[@]}" shell am start -W -a android.intent.action.MAIN \
    -c "$category" -n "$resolved" | tee "$out/launch.txt"
  grep -xq 'Status: ok' "$out/launch.txt"
  sleep 1
  "${adb_cmd[@]}" shell input keyevent KEYCODE_DPAD_CENTER
else
  "${adb_cmd[@]}" shell am start -W -n "$resolved" | tee "$out/launch.txt"
  grep -xq 'Status: ok' "$out/launch.txt"
fi

wait_log() {
  local pattern=$1
  local pid
  for _ in {1..40}; do
    pid="$("${adb_cmd[@]}" shell pidof "$package" | tr -d '\r')"
    test -n "$pid"
    "${adb_cmd[@]}" logcat -d --pid="$pid" -s HDR210SystemProbe:I > "$out/playback.log"
    if grep -q PLAYBACK_ERROR "$out/playback.log"; then
      cat "$out/playback.log" >&2
      return 1
    fi
    if grep -Eq "$pattern" "$out/playback.log"; then return 0; fi
    sleep 0.4
  done
  echo "Missing evidence: $pattern" >&2
  cat "$out/playback.log" >&2
  return 1
}

dump_ui() {
  "${adb_cmd[@]}" shell uiautomator dump /data/local/tmp/hdr210-ui.xml >/dev/null
  "${adb_cmd[@]}" exec-out cat /data/local/tmp/hdr210-ui.xml > "$1"
}

read_xy() {
  python3 - "$1" "$2" <<'PYXY'
import re, sys, xml.etree.ElementTree as ET
root = ET.parse(sys.argv[1]).getroot()
selector = sys.argv[2]
for node in root.iter("node"):
    if node.get("resource-id", "").endswith(":id/" + selector) or node.get("text", "") == selector:
        x0, y0, x1, y1 = map(int, re.findall(r"-?[0-9]+", node.attrib["bounds"]))
        print((x0 + x1) // 2, (y0 + y1) // 2)
        break
else:
    raise SystemExit("Missing view: " + selector)
PYXY
}

tap_id() {
  local id=$1 x y
  dump_ui "$out/ui-$id.xml"
  read -r x y < <(read_xy "$out/ui-$id.xml" "$id")
  "${adb_cmd[@]}" shell input tap "$x" "$y"
}

if [[ "$flavor" == mobile ]]; then
  dump_ui "$out/ui-before-playback.xml"
  read -r sample_x sample_y < <(read_xy "$out/ui-before-playback.xml" "SDR 样片")
  read -r pause_x pause_y < <(read_xy "$out/ui-before-playback.xml" play_pause)
  "${adb_cmd[@]}" shell input tap "$sample_x" "$sample_y"
fi

wait_log "FIRST_FRAME flavor=$flavor renderer=surfaceview"
if [[ "$flavor" == tv ]]; then
  "${adb_cmd[@]}" shell input keyevent KEYCODE_DPAD_RIGHT KEYCODE_DPAD_RIGHT KEYCODE_DPAD_CENTER
  wait_log "CONTROL pause"
  "${adb_cmd[@]}" exec-out screencap -p > "$out/first-frame.png"
  "${adb_cmd[@]}" shell input keyevent KEYCODE_DPAD_RIGHT KEYCODE_DPAD_CENTER
  wait_log "SEEK_APPLIED position_ms=[1-9]"
  "${adb_cmd[@]}" shell input keyevent KEYCODE_DPAD_LEFT KEYCODE_DPAD_CENTER
else
  "${adb_cmd[@]}" shell input tap "$pause_x" "$pause_y"
  wait_log "CONTROL pause"
  "${adb_cmd[@]}" exec-out screencap -p > "$out/first-frame.png"
  tap_id seek_forward
  wait_log "SEEK_APPLIED position_ms=[1-9]"
  "${adb_cmd[@]}" shell wm user-rotation lock 1
  wait_log "RESTORE position_ms=[1-9][0-9]* should_play=false"
  wait_log "RESTORED_READY position_ms=[1-9][0-9]* should_play=false"
  python3 - "$out/playback.log" <<'PYROT'
import pathlib, re, sys
log = pathlib.Path(sys.argv[1]).read_text()
seek = re.search(r"CONTROL seek from_ms=\d+ to_ms=(\d+)", log)
restore = re.search(r"RESTORE position_ms=(\d+) should_play=false", log)
assert seek and restore
ready = re.search(r"RESTORED_READY position_ms=(\d+) should_play=false", log[restore.end():])
assert ready
requested, saved, ready = (int(m.group(1)) for m in (seek, restore, ready))
assert abs(requested - saved) <= 150 and abs(saved - ready) <= 150, (requested, saved, ready)
print(f"Rotation position retained: requested={requested} saved={saved} ready={ready} ms")
PYROT
  "${adb_cmd[@]}" exec-out screencap -p > "$out/rotation-paused.png"
  tap_id play_pause
fi
wait_log "CONTROL resume position_ms=[1-9]"
wait_log "PLAYBACK_ENDED"
grep -q 'CAPS ' "$out/playback.log"
grep -q 'DECODER name=' "$out/playback.log"
grep -q 'FORMAT mime=video/avc' "$out/playback.log"
test -s "$out/first-frame.png"
"${adb_cmd[@]}" exec-out screencap -p > "$out/playback-finished.png"
sha256sum "$apk" > "$out/apk.sha256"
echo "PASS: $flavor system SDR playback and controls on $serial (not HDR210 or real hardware)"
