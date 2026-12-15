#!/usr/bin/env bash
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
ffmpeg -hide_banner -loglevel error -y -f lavfi -i testsrc2=s=160x90:r=24:d=8 \
  -vf format=yuv420p -c:v libx264 -threads 1 -crf 26 -preset medium -movflags +faststart \
  -color_primaries bt709 -color_trc bt709 -colorspace bt709 "$here/app/src/main/assets/system-baseline.mp4"
