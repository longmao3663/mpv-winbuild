#!/usr/bin/env bash
# Isolated API35 Android phone AVD, compressed file only. Never transfers G2 readback.
set -euo pipefail
[[ $# = 7 ]] || {
    echo "usage: $0 EMULATOR_SERIAL APK FROZEN_BUNDLE SHA256SUMS NEW_OUT main_OR_padded_OR_wrong-mode default_OR_unorm" >&2
    exit 2
}
serial=$1; apk=$(realpath "$2"); bundle=$(realpath "$3"); manifest=$(realpath "$4")
out=$(realpath -m "$5"); input=$6; fmt=$7
[[ "$serial" =~ ^emulator-[0-9]+$ && ("$fmt" = default || "$fmt" = unorm) ]]
case "$input" in
main) n=3; enc=1; mp4=main-main10.mp4; ref=main-linux.pxr;;
padded) n=6; enc=2; mp4=padded-cropped-main10.mp4; ref=padded-linux.pxr;;
wrong-mode) n=6; enc=2; mp4=main-main10.mp4; ref=main-linux.pxr;;
*) exit 2;;
esac
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
adb=${ADB:?provide isolated emulator ADB wrapper}
pkg=dev.hdr210.linkedsurface
a() { "$adb" -s "$serial" "$@"; }
mkdir "$out"
for property in ro.kernel.qemu=1 ro.build.version.sdk=35 ro.product.cpu.abilist=x86_64 ro.hardware.vulkan=ranchu sys.boot_completed=1; do
    value=$(a shell getprop "${property%%=*}" | tr -d '\r')
    [[ "${property%%=*}=$value" = "$property" ]] || { echo "Refusing unexpected AVD property $property" >&2; exit 3; }
    echo "$property" >>"$out/device.txt"
done
if a shell pm path "$pkg" | grep -q '^package:'; then
    echo 'refusing to replace pre-existing QA package' >&2; exit 3
fi
python3 - "$manifest" "$bundle" "$mp4" "$ref" "$apk" "$out" <<'PY'
import hashlib
from pathlib import Path
import re,sys,zipfile
manifest,bundle,clip,ref,apk,out=sys.argv[1:]
bundle=Path(bundle); out=Path(out); inputs={}
valid=re.compile(r"([0-9a-f]{64}) +\*?(assets/(?:[A-Z0-9_]+\.spv|hdr_configuration\.bin|pq_encode\.bin|pq_decode\.bin|worker\.settings|renderer\.settings)|libhdr210_linked\.so|lib/libav(?:codec|format|util)\.so|main-main10\.mp4|padded-cropped-main10\.mp4|(?:main|padded)-linux\.pxr)")
for line in Path(manifest).read_text().splitlines():
    m=valid.fullmatch(line)
    if not m: raise SystemExit("invalid frozen manifest entry")
    if m[2] in inputs: raise SystemExit("duplicate frozen manifest entry")
    inputs[m[2]]=m[1]
assets=sorted(n for n in inputs if n.startswith("assets/"))
assert len(assets)==25 and sum(n.endswith(".spv") for n in assets)==20
libs=("libhdr210_linked.so","lib/libavformat.so","lib/libavcodec.so","lib/libavutil.so")
for n in [*assets,*libs,clip,ref]:
    p=(bundle/n).resolve()
    assert bundle in p.parents
    assert hashlib.sha256(p.read_bytes()).hexdigest()==inputs[n],f"unverified host input {n}"
with zipfile.ZipFile(apk) as z:
    assert set(n for n in z.namelist() if n.startswith("lib/x86_64/"))=={f"lib/x86_64/{Path(n).name}" for n in libs}
    assert not any(n.endswith((".pxr",".hgp",".p010")) for n in z.namelist())
    for n in libs:
        raw=z.read(f"lib/x86_64/{Path(n).name}")
        assert hashlib.sha256(raw).hexdigest()==inputs[n],f"unverified APK library {n}"
(out/"assets.txt").write_text("\n".join(assets)+"\n")
lines=[f"{inputs[n]}  {n}\n" for n in assets]+[f"{inputs[clip]}  source.mp4\n"]
(out/"guest-expected.sha256").write_text("".join(sorted(lines)))
print("Host pins verified (20 shaders, 5 profile/config files, MP4, host-only G2 reference, 4 packaged libraries).")
PY
sha256sum "$apk" >"$out/apk.sha256"
cp "$manifest" "$out/frozen.sha256"
installed=0
cleanup() {
    local s=$?
    if ((installed)); then a uninstall "$pkg" | tee "$out/uninstall.txt" || :; fi
    printf 'encoded_surface_exit=%s\n' "$s" >"$out/exit.txt"
}
trap cleanup EXIT
a install --no-streaming "$apk" | tee "$out/install.txt"
installed=1
grep -Fxq Success "$out/install.txt"
a shell run-as "$pkg" mkdir -p files/assets
# Stream to app-private data via tar. The allowlisted inputs below are exactly those just SHA-checked.
(
    cd "$bundle"
    tar -cf - -T "$out/assets.txt"
) | a shell -T "run-as $pkg sh -c 'umask 077; cd files && tar -xf -'"
a shell -T "run-as $pkg sh -c 'umask 077; cat >files/source.mp4'" <"$bundle/$mp4"
a shell -T "run-as $pkg sh -c 'cd files && sha256sum source.mp4 assets/*'" </dev/null | tr -d '\r' | sort >"$out/guest-inputs.sha256"
diff -u "$out/guest-expected.sha256" "$out/guest-inputs.sha256"
if [[ "$fmt" = unorm ]]; then force=true; else force=false; fi
a shell am start -W -n "$pkg/.ProbeActivity" --ei encoded_mode "$enc" --ez force_unorm "$force" | tee "$out/start.txt"
grep -Fxq 'Status: ok' "$out/start.txt"
result=''
for i in {1..160}; do
    result=$(a shell run-as "$pkg" cat files/result.txt 2>/dev/null | tr -d '\r' || :)
    if [[ "$result" == PASS* || "$result" == FAIL* ]]; then break; fi
    sleep 1
done
printf '%s\n' "$result" | tee "$out/app-result.txt"
pid=$(a shell pidof -s "$pkg" | tr -d '\r' || :)
if [[ "$pid" =~ ^[0-9]+$ ]]; then
    a logcat -d --pid="$pid" >"$out/logcat.txt"
else
    a logcat -d -t 2000 -s HDR210Linked:V HDR210LinkedSurface:V AndroidRuntime:E >"$out/logcat.txt"
fi
a shell run-as "$pkg" find files -maxdepth 2 -type f | tr -d '\r' | sort >"$out/device-files.txt"
if grep -E '\.(hgp|pxr|p010|yuv)$' "$out/device-files.txt"; then
    echo 'unexpected raw input/capture file in app data' >&2; exit 3
fi
if [[ "$input" = wrong-mode ]]; then
    [[ "$result" = 'FAIL native start rc=-1' || "$result" = 'FAIL native step rc=-1' ]]
    if grep -E 'PRESENT_QUEUED|PIXELCOPY_OK' "$out/logcat.txt" ||
       grep -E '\.(rgba8|png)$' "$out/device-files.txt"; then
        echo 'unexpected display or capture after input rejection' >&2; exit 4
    fi
    echo 'PASS: normal-size MP4 in padded mode was rejected before any presentation or capture.' | tee "$out/wrong-mode.txt"
    exit 0
fi
captures=$((2*n+1))
[[ "$result" = "PASS $captures sRGB PixelCopy captures; idle held frame; 2 epochs; stale and ordinal guards" ]]
[[ "$(grep -c 'NATIVE_START epoch=[12].* rc=0' "$out/logcat.txt")" = 2 ]]
[[ "$(grep -c 'NATIVE_STEP epoch=[12] ordinal=[1-6] rc=0' "$out/logcat.txt")" = $((2*n)) ]]
[[ "$(grep -c 'ORDINAL_REJECT epoch=[12] .* rc=-4' "$out/logcat.txt")" = 4 ]]
[[ "$(grep -c 'STALE_REJECT old_epoch=1 active_epoch=2 ordinal=1 rc=-3' "$out/logcat.txt")" = 1 ]]
[[ "$(grep -c 'SURFACE_DESTROYED_JOINED epoch=[12] rc=0' "$out/logcat.txt")" = 2 ]]
[[ "$(grep -c 'PIXELCOPY_OK stage=' "$out/logcat.txt")" = "$captures" ]]
grep -E 'DECODE_FEED|DECODE_DRAIN|PRESENT_QUEUED|NATIVE_STEP|ORDINAL_REJECT|STALE_REJECT|SURFACE_DESTROYED_JOINED|PIXELCOPY_OK' "$out/logcat.txt" >"$out/lifecycle.txt"
parts=(e1-held)
for epoch in 1 2; do
    for ((i=1;i<=n;++i)); do parts+=("e$epoch-f$i"); done
done
for part in "${parts[@]}"; do
    a exec-out run-as "$pkg" cat "files/$part.rgba8" >"$out/$part.rgba8"
    a exec-out run-as "$pkg" cat "files/$part.png" >"$out/$part.png"
done
python3 -B "$root/verify-encoded.py" "$bundle/$ref" "$out" "$input" "$fmt" | tee "$out/pixelcopy-compare.txt"
sha256sum "$out"/*.rgba8 >"$out/captures.sha256"
