#!/usr/bin/env bash
# No APK, devices, protected assets or signing identity required.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
src="$here/../../src/main/java/dev/hdr210/preview"
out="$(mktemp -d "${TMPDIR:-/tmp}/hdr210-telemetry-tests.XXXXXX")"
trap 'find "$out" -depth -delete' EXIT
javac -encoding UTF-8 -d "$out" "$here/TelemetryTest.java" \
    "$src/PreviewOutput.java" "$here/OutputLeaseTest.java" "$src/PreviewPolicy.java" "$src/PauseGate.java" "$src/JavaTiming.java" "$src/NativeTiming.java" "$here/ControllerPhasesTest.java" "$src/ControllerPhases.java"
java -cp "$out" dev.hdr210.preview.TelemetryTest
java -ea -cp "$out" dev.hdr210.preview.OutputLeaseTest
java -ea -cp "$out" dev.hdr210.preview.ControllerPhasesTest "$@"
