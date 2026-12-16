#!/usr/bin/env bash
set -euo pipefail
umask 077
cd "$(dirname "$0")"
out=$(mktemp -d "${TMPDIR:-/tmp}/pq-step-tests.XXXXXX")
echo "Host test binaries: $out"
includes="${VULKAN_INCLUDE_DIR:-/usr/include}"
flags=(-std=c11 -Wall -Wextra -Werror -I. -I"$includes" -fsanitize=undefined -fno-sanitize-recover=all)
cc "${flags[@]}" tests/pattern.c -lm -o "$out/pattern"
"$out/pattern" | python3 tests/decimal_check.py
jdk="${JAVA_HOME:-$(dirname "$(dirname "$(readlink -f "$(command -v javac)")")")}"
cc "${flags[@]}" -Itests/platform -I"$jdk/include" -I"$jdk/include/linux" \
    tests/wsi.c -lm -l:libvulkan.so.1 -o "$out/wsi"
"$out/wsi"
cc "${flags[@]}" pq_probe.c -lm -l:libvulkan.so.1 -o "$out/host"
flock -w 90 /tmp/mpv-hdr210-perf.lock "$out/host"
