#!/usr/bin/env bash
# Test only this app on already booted isolated AVD, via D-pad, without settings changes.
set -euo pipefail
[[ $# = 5 ]] || { echo "usage: $0 EMULATOR_SERIAL APK NEW_EVIDENCE_DIR tv_OR_phone positive_OR_negative_OR_any" >&2; exit 2; }
serial=$1; apk=$(realpath "$2"); out=$(realpath -m "$3"); form=$4; v=$5
[[ $serial =~ ^emulator-[0-9]+$ && ($form = tv || $form = phone) && ($v = positive || $v = negative || $v = any) ]]
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
adb=${ADB:?set ADB to isolated lab wrapper}
pkg=dev.hdr210.tvreadiness
a() { "$adb" -s "$serial" "$@"; }
mkdir "$out"
test "$(a shell getprop ro.kernel.qemu | tr -d '\r')" = 1
test "$(a shell getprop sys.boot_completed | tr -d '\r')" = 1
abis=$(a shell getprop ro.product.cpu.abilist | tr -d '\r')
[[ ",$abis," = *,x86_64,* ]]
if [[ $form = tv ]]; then
    a shell pm list features | grep -Fq 'feature:android.software.leanback'
    category=android.intent.category.LEANBACK_LAUNCHER; leanback=1
else
    category=android.intent.category.LAUNCHER; leanback=0
fi
if a shell pm path "$pkg" | grep -q '^package:'; then
    echo 'refusing to replace an existing probe app' >&2; exit 3;
fi
installed=0
cleanup() {
    local s=$?
    if ((installed)); then a uninstall "$pkg" | tee "$out/uninstall.txt" || :; fi
    printf 'readiness_test_exit=%s\n' "$s" >"$out/exit.txt"
}
trap cleanup EXIT
sha256sum "$apk" >"$out/apk.sha256"
a install --no-streaming "$apk" | tee "$out/install.txt"
installed=1
grep -Fxq Success "$out/install.txt"
component=$(a shell cmd package resolve-activity --brief -a android.intent.action.MAIN -c "$category" "$pkg" | tr -d '\r' | tail -1)
[[ "$component" = "$pkg/.ReadinessActivity" ]]
printf '%s\n' "$component" >"$out/launcher-component.txt"
a shell am start -W -a android.intent.action.MAIN -c "$category" -n "$component" | tee "$out/launch.txt"
grep -Fxq 'Status: ok' "$out/launch.txt"
# The app does not scan automatically. Its Run button has the initial remote focus.
a shell run-as "$pkg" test ! -f files/readiness.json
a shell input keyevent KEYCODE_DPAD_CENTER
pid=$(a shell pidof -s "$pkg" | tr -d '\r')
[[ "$pid" =~ ^[0-9]+$ ]]
logs() { a logcat -d --pid="$pid" -s HDR210Readiness:V AndroidRuntime:E; }
await_report() {
    local expected=$1 t n
    for t in {1..70}; do
        logs >"$out/logcat.txt"
        n=$(grep -c 'REPORT_READY' "$out/logcat.txt" || :)
        [[ $n = "$expected" ]] && return 0
        if grep -q REPORT_FAILED "$out/logcat.txt"; then cat "$out/logcat.txt"; return 1; fi
        sleep 1
    done
    cat "$out/logcat.txt"
    return 1
}
await_report 1
a exec-out run-as "$pkg" cat files/readiness.json >"$out/readiness.json"
python3 -B "$root/verify-report.py" "$out/readiness.json" --leanback "$leanback" --vulkan "$v" --jni-abi x86_64 | tee "$out/schema.txt"
a shell input keyevent KEYCODE_DPAD_CENTER
await_report 2
a exec-out run-as "$pkg" cat files/readiness.json >"$out/readiness-repeat.json"
cmp "$out/readiness.json" "$out/readiness-repeat.json"
echo 'PASS repeated D-pad run yielded byte-identical local JSON' | tee -a "$out/schema.txt"
a shell input keyevent KEYCODE_DPAD_RIGHT
a shell input keyevent KEYCODE_DPAD_CENTER
for i in {1..10}; do
   logs >"$out/logcat.txt"
   grep -q 'USER_VIEWED_JSON' "$out/logcat.txt" && break
   sleep 1
done
grep -q 'USER_VIEWED_JSON' "$out/logcat.txt"
echo 'PASS D-pad opened JSON viewer' | tee -a "$out/schema.txt"
sha256sum "$out/readiness.json" >"$out/report.sha256"
