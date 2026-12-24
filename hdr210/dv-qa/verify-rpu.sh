#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Run the real decoder tests for malformed/valid/reused/no-RPU frames.
# Usage: verify-rpu.sh FFmpeg-prefix generated-fixtures-dir approved-scratch-dir [--expect-old-bug]
set -euo pipefail
qa="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
prefix="$(realpath -e "$1")"
fixtures="$(realpath -e "$2")"
out="$(realpath -e "$3")"
flags=()
if [[ ${4:-} == --expect-old-bug ]]; then flags+=(-DEXPECT_STALE); fi
python3 "$qa/rpu-fixtures.py" --fixtures "$fixtures" --output "$out"
cc -std=gnu11 "${flags[@]}" -I"$prefix/include" "$qa/rpu-regression.c" \
  -L"$prefix/lib" -Wl,-rpath,"$prefix/lib" -lavformat -lavcodec -lavutil -o "$out/decoder-probe"
export LD_LIBRARY_PATH="$prefix/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
# Explicitly prove the decoder uses the requested prefix rather than distro libraries.
for name in libavcodec.so.63 libavformat.so.63 libavutil.so.61; do
    expected="$(realpath "$prefix/lib/$name")"
    actual="$(ldd "$out/decoder-probe" | awk -v name="$name" '$1==name { print $3 }')"
    [[ -n "$actual" && "$(realpath "$actual")" == "$expected" ]] || {
        echo "Unexpected decoder library $name: $actual" >&2; exit 1;
    }
done
for x in p5 p7mel p7fel p81 p84; do
  for threads in 1 2; do
    DV_TEST_THREADS="$threads" "$out/decoder-probe" "$fixtures/$x.hevc" "$fixtures/bl.hevc" "$out/$x-invalid-second.hevc"
  done
done
if [[ ${4:-} != --expect-old-bug ]]; then
  for threads in 1 2; do
    DV_TEST_THREADS="$threads" "$out/decoder-probe" "$fixtures/p5.hevc" "$fixtures/bl.hevc" "$out/p5-invalid-reuse-norpu.hevc" reuse
  done
fi
