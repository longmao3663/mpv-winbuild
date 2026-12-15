#!/usr/bin/env bash
# Phone AVD only. Does not launch the emulator, touch Media3, or operate a physical device.
set -euo pipefail
[[ $# = 5 ]] || {
    echo "usage: $0 EMULATOR_SERIAL APK NEW_RESULTS_DIR PXR2_EVIDENCE DEFAULT_OR_BOTH" >&2
    exit 2
}
serial=$1
apk=$(realpath "$2")
out=$(realpath -m "$3")
pxr=$(realpath "$4")
mode=$5
[[ $serial =~ ^emulator-[0-9]+$ && ($mode = default || $mode = both) ]]
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
adb=${ADB:?set ADB to the isolated Android ADB wrapper}
pkg=dev.hdr210.surface
a() { "$adb" -s "$serial" "$@"; }
mkdir "$out"
for property in ro.kernel.qemu=1 ro.build.version.sdk=35 ro.product.cpu.abilist=x86_64 ro.hardware.vulkan=ranchu sys.boot_completed=1; do
   key=${property%%=*}
   value=$(a shell getprop "$key" | tr -d '\r')
   [[ "$key=$value" = "$property" ]] || { echo "refusing unexpected AVD property $key=$value" >&2; exit 2; }
   printf '%s\n' "$property" >>"$out/device.txt"
done
if a shell pm path "$pkg" | grep -q '^package:'; then echo 'refusing to overwrite a pre-existing package' >&2; exit 3; fi
sha256sum "$apk" >"$out/apk.sha256"
python3 "$root/fixtures.py" "$pxr" "$out/fixtures" | tee "$out/guest-fixtures-expected.sha256"
installed=0
cleanup() {
   local s=$?
   if (( installed )); then a uninstall "$pkg" | tee "$out/uninstall.txt" || :; fi
   printf 'surface_test_exit=%s\n' "$s" >"$out/exit.txt"
}
trap cleanup EXIT
a install --no-streaming "$apk" | tee "$out/install.txt"
grep -Fxq Success "$out/install.txt"
installed=1
a shell run-as "$pkg" mkdir -p files
for f in swatch.rgba16 bright.rgba16 dark.rgba16; do
   a shell -T "run-as $pkg sh -c 'cat >files/$f'" <"$out/fixtures/$f"
done
a shell run-as "$pkg" sha256sum files/bright.rgba16 files/dark.rgba16 files/swatch.rgba16 | tr -d '\r' | sed 's|  files/|  |' >"$out/guest-fixtures.sha256"
diff -u "$out/guest-fixtures-expected.sha256" "$out/guest-fixtures.sha256"
stage() {
   local label=$1 force_unorm=$2 d pid part result now
   d="$out/$label"
   mkdir "$d"
   a shell am force-stop "$pkg"
   a shell run-as "$pkg" rm -f files/result.txt
   a shell am start -W -n "$pkg/.ProbeActivity" --ez force_unorm "$force_unorm" | tee "$d/start.txt"
   grep -Fxq 'Status: ok' "$d/start.txt"
   result=""
   for now in {1..90}; do
      result=$(a shell run-as "$pkg" cat files/result.txt 2>/dev/null | tr -d '\r' || :)
      if [[ "$result" == PASS* || "$result" == FAIL* ]]; then break; fi
      sleep 1
   done
   printf '%s\n' "$result" | tee "$d/app-result.txt"
   pid=$(a shell pidof -s "$pkg" | tr -d '\r' || :)
   if [[ $pid =~ ^[0-9]+$ ]]; then
      a logcat -d --pid="$pid" -s HDR210Surface:V AndroidRuntime:E >"$d/logcat.txt"
   else
      a logcat -d -t 1000 -s HDR210Surface:V AndroidRuntime:E >"$d/logcat.txt"
   fi
   [[ "$result" == 'PASS 5 sRGB PixelCopy captures; generations=2; recreations=1' ]]
   [[ "$(grep -c 'SURFACE_CREATED generation=' "$d/logcat.txt")" == 2 ]]
   [[ "$(grep -c 'SURFACE_DESTROYED generation=1' "$d/logcat.txt")" == 1 ]]
   [[ "$(grep -c 'VK_KHR_android_surface + VK_KHR_swapchain' "$d/logcat.txt")" == 2 ]]
   [[ "$(grep -c 'vkQueuePresentKHR frame' "$d/logcat.txt")" == 5 ]]
   [[ "$(grep -c 'PIXELCOPY_OK stage=' "$d/logcat.txt")" == 5 ]]
   if [[ "$force_unorm" == true ]]; then
      [[ "$(grep -c 'colorspace=0 (SRGB_NONLINEAR) attachment_srgb=0' "$d/logcat.txt")" == 2 ]]
   fi
   grep -E 'VK_KHR_android_surface|PIXELCOPY_OK|SURFACE_DESTROYED' "$d/logcat.txt" | tee "$d/trace.txt"
   for part in swatch wrong-tag bright dark bright-recreated; do
      a exec-out run-as "$pkg" cat "files/$part.rgba8" >"$d/$part.rgba8"
      a exec-out run-as "$pkg" cat "files/$part.png" >"$d/$part.png"
   done
   sha256sum "$d"/*.rgba8 >"$d/capture.sha256"
   python3 "$root/verify.py" "$out/fixtures" "$d" | tee "$d/compare.txt"
}
stage default false
if [[ "$mode" = both ]]; then stage forced-unorm true; fi
