#!/usr/bin/env bash
# The already booted, isolated Vulkan API35 phone AVD only. No native renderer source here.
set -euo pipefail
[[ $# = 7 ]] || {
  echo "usage: $0 EMULATOR_SERIAL APK FROZEN_BUNDLE SHA256SUMS NEW_EVIDENCE_DIR main_OR_fork default_OR_unorm" >&2; exit 2;
}
serial=$1; apk=$(realpath "$2"); bundle=$(realpath "$3"); manifest=$(realpath "$4")
out=$(realpath -m "$5"); seq=$6; mode=$7
[[ "$serial" =~ ^emulator-[0-9]+$ && ("$seq" = main || "$seq" = fork) && ("$mode" = default || "$mode" = unorm) ]]
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
adb=${ADB:?provide isolated emulator ADB wrapper}
pkg=dev.hdr210.linkedsurface
a() { "$adb" -s "$serial" "$@"; }
mkdir "$out"
for property in ro.kernel.qemu=1 ro.build.version.sdk=35 ro.product.cpu.abilist=x86_64 ro.hardware.vulkan=ranchu sys.boot_completed=1; do
    value=$(a shell getprop "${property%%=*}" | tr -d '\r')
    [[ "${property%%=*}=$value" = "$property" ]] || { echo "Refusing unexpected emulator property $property" >&2; exit 3; }
    echo "$property" >>"$out/device.txt"
done
if a shell pm path "$pkg" | grep -q '^package:'; then
  echo 'refusing to replace pre-existing QA package' >&2; exit 3
fi
python3 - "$manifest" "$bundle" "$seq" "$apk" "$out" <<'PY'
import hashlib
from pathlib import Path
import re,sys,zipfile
manifest,bundle,seq,apk,out=sys.argv[1:]
bundle=Path(bundle); out=Path(out)
inputs={}
valid=re.compile(r"([0-9a-f]{64}) +\*?(assets/(?:[A-Z0-9_]+\.spv|hdr_configuration\.bin|pq_encode\.bin|pq_decode\.bin|worker\.settings|renderer\.settings)|libhdr210_linked\.so|(?:main|fork)(?:\.hgp|-linux\.pxr))")
for line in Path(manifest).read_text().splitlines():
    m=valid.fullmatch(line)
    if not m: raise SystemExit("invalid frozen manifest line")
    if m[2] in inputs: raise SystemExit("duplicate frozen manifest entry")
    inputs[m[2]]=m[1]
assets=sorted(n for n in inputs if n.startswith("assets/"))
assert len(assets)==25 and sum(n.endswith(".spv") for n in assets)==20
assert all(n in inputs for n in ("libhdr210_linked.so",f"{seq}.hgp",f"{seq}-linux.pxr"))
source=f"{seq}.hgp"
for n in [*assets,"libhdr210_linked.so",source,f"{seq}-linux.pxr"]:
    p=(bundle/n).resolve()
    assert bundle in p.parents, "bundle path leaves private fixture directory"
    assert hashlib.sha256(p.read_bytes()).hexdigest()==inputs[n], f"frozen evidence mismatch {n}"
with zipfile.ZipFile(apk) as z:
    lib=z.read("lib/x86_64/libhdr210_linked.so")
    assert hashlib.sha256(lib).hexdigest()==inputs["libhdr210_linked.so"], "APK native library not pinned"
(out/"assets.txt").write_text("\n".join(assets)+"\n")
lines=[f"{inputs[n]}  {n}\n" for n in assets]+[f"{inputs[source]}  source.hgp\n"]
(out/"guest-expected.sha256").write_text("".join(sorted(lines)))
print("Host pins verified: 20 SPIR-V, 5 inputs for controller/config, HGP3 input, G2 QA reference, and native library in APK.")
PY
sha256sum "$apk" >"$out/apk.sha256"
cp "$manifest" "$out/frozen.sha256"
installed=0
cleanup() {
    local s=$?
    if ((installed)); then a uninstall "$pkg" | tee "$out/uninstall.txt" || :; fi
    printf 'linked_surface_exit=%s\n' "$s" >"$out/exit.txt"
}
trap cleanup EXIT
a install --no-streaming "$apk" | tee "$out/install.txt"
installed=1
grep -Fxq Success "$out/install.txt"
a shell run-as "$pkg" mkdir -p files/assets
while IFS= read -u 9 -r asset; do
    a shell -T "run-as $pkg sh -c 'cat >files/$asset'" <"$bundle/$asset"
done 9< "$out/assets.txt"
a shell -T "run-as $pkg sh -c 'cat >files/source.hgp'" <"$bundle/$seq.hgp"
# Never send the G2 readback to the Android app. Only HGP3 P010 and runtime assets go in.
while IFS= read -u 9 -r rel; do
    a shell run-as "$pkg" sha256sum "files/$rel" </dev/null
done 9< <(cat "$out/assets.txt"; echo source.hgp) | tr -d '\r' | sed 's|  files/|  |' | sort >"$out/guest-inputs.sha256"
diff -u "$out/guest-expected.sha256" "$out/guest-inputs.sha256"
if [[ "$mode" = unorm ]]; then force=true; else force=false; fi
a shell am start -W -n "$pkg/.ProbeActivity" --ez force_unorm "$force" | tee "$out/start.txt"
grep -Fxq 'Status: ok' "$out/start.txt"
result=''
for i in {1..150}; do
   result=$(a shell run-as "$pkg" cat files/result.txt 2>/dev/null | tr -d '\r' || :)
   if [[ "$result" == PASS* || "$result" == FAIL* ]]; then break; fi
   sleep 1
done
printf '%s\n' "$result" | tee "$out/app-result.txt"
pid=$(a shell pidof -s "$pkg" | tr -d '\r' || :)
if [[ "$pid" =~ ^[0-9]+$ ]]; then
   a logcat -d --pid="$pid" >"$out/logcat.txt"
else
   a logcat -d -t 1500 -s HDR210LinkedSurface:V AndroidRuntime:E >"$out/logcat.txt"
fi
[[ "$result" = 'PASS 7 sRGB PixelCopy captures; idle held frame; 2 epochs; stale and ordinal guards' ]]
[[ "$(grep -c 'NATIVE_START epoch=[12].* rc=0' "$out/logcat.txt")" = 2 ]]
[[ "$(grep -c 'NATIVE_STEP epoch=[12] ordinal=[123] rc=0' "$out/logcat.txt")" = 6 ]]
[[ "$(grep -c 'ORDINAL_REJECT epoch=[12] .* rc=-4' "$out/logcat.txt")" = 4 ]]
[[ "$(grep -c 'STALE_REJECT old_epoch=1 active_epoch=2 ordinal=1 rc=-3' "$out/logcat.txt")" = 1 ]]
[[ "$(grep -c 'SURFACE_DESTROYED_JOINED epoch=[12] rc=0' "$out/logcat.txt")" = 2 ]]
[[ "$(grep -c 'PIXELCOPY_OK stage=' "$out/logcat.txt")" = 7 ]]
grep -E 'NATIVE_START|NATIVE_STEP|ORDINAL_REJECT|STALE_REJECT|SURFACE_DESTROYED_JOINED|PIXELCOPY_OK'     "$out/logcat.txt" >"$out/lifecycle.txt"
for part in e1-f1 e1-held e1-f2 e1-f3 e2-f1 e2-f2 e2-f3; do
   a exec-out run-as "$pkg" cat "files/$part.rgba8" >"$out/$part.rgba8"
   a exec-out run-as "$pkg" cat "files/$part.png" >"$out/$part.png"
done
python3 "$root/verify.py" "$bundle/$seq-linux.pxr" "$out" "$seq" --logcat "$out/logcat.txt" --mode "$mode" | tee "$out/pixelcopy-compare.txt"
sha256sum "$out"/*.rgba8 >"$out/captures.sha256"
