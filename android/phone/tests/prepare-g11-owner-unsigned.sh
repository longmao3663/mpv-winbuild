#!/usr/bin/env bash
# Owner-local build only. This never invokes apk signing, adb, upload or sharing.
set -euo pipefail
umask 077
[[ $# == 4 || $# == 5 ]] || {
    echo "usage: $0 PREVIOUS_VERIFIED_PRIVATE_MAIN SDR_SK24_SO NDK_LLVM_BIN NEW_LOCAL_OUTPUT [ARM64_AC3_BUILD]" >&2
    exit 2
}
root="$(git -C "$(dirname "$0")" rev-parse --show-toplevel)"
[[ -z "$(git -C "$root" status --porcelain)" ]]
old="$1"
sdr="$2"
llvm="$3"
ac3=${5:-}
[[ -z "$ac3" || "$ac3" = /* ]] || { echo 'use an absolute AC-3 build path' >&2; exit 2; }
flags=(--offline --no-daemon --max-workers=1 '-Dorg.gradle.jvmargs=-Xmx480m -XX:ActiveProcessorCount=2 -Dfile.encoding=UTF-8' --console=plain)
[[ "$old" = /* && "$sdr" = /* && "$llvm" = /* ]] || {
    echo "private input paths and NDK bin directory must be absolute" >&2; exit 2
}
out="$(python3 - "$root" "$4" <<'PY'
from pathlib import Path
import sys
r,p=map(lambda x: Path(x).resolve(),sys.argv[1:])
if p.is_relative_to(r) or p.exists() or p.is_symlink():
    raise SystemExit("owner build needs a new scratch directory outside source")
print(p)
PY
)"
mkdir -- "$out"
head="$(git -C "$root" rev-parse HEAD)"
printf 'App source commit %s\n' "$head" | tee "$out/source.txt"
for tree in bare private; do
    mkdir -- "$out/$tree"
    git -C "$root" archive --format=tar "$head" android | tar -x -C "$out/$tree"
done
(
    cd "$out/bare/android"
    gradle "${flags[@]}" :phone:assembleRelease
    python3 -B phone/tests/verify-release.py
) 2>&1 | tee "$out/bare-build.log"
(
    cd "$out/private/android"
    main="$PWD/phone/src/main"
    python3 -B phone/tests/stage-g11-owner-inputs.py "$old" "$sdr" "$main"
    python3 -B phone/tests/verify-dual-inputs.py inputs "$main" "$llvm"
    extra=()
    if [[ -n "$ac3" ]]; then
        python3 -B phone/compat-ac3/stage.py "$ac3" "$llvm" arm64-v8a "$out/ac3"
        flags+=("-PbdavAc3Dir=$out/ac3")
        extra+=(--ac3-stage "$out/ac3")
    fi
    gradle "${flags[@]}" -Phdr210ControllerPhases=true :phone:assembleRelease
    apk="$out/HDR210-G11-M2TS-1.4.1-owner-unsigned.apk"
    cp -- phone/build/outputs/apk/release/phone-release-unsigned.apk "$apk"
    python3 -B phone/tests/verify-dual-inputs.py archive "$apk" "$ANDROID_HOME/build-tools/35.0.0" "${extra[@]}"
    sha256sum "$apk" | tee "$out/SHA256SUMS"
) 2>&1 | tee "$out/private-build.log"
