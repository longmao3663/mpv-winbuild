# Private linked Android Surface QA

This package builds the QA Activity only. Its native JNI renderer is built separately
from the HDR210 SDK's `tools/android-window/` path and passed in as a frozen x86_64
debug ELF. This directory does not change the Media3 baseline, standalone display smoke,
or HDR210 implementation. No test input or stock/recovered assets are committed here.

The Android app receives **HGP3 limited-range P010** and renderer assets in its own private
data directory. The G2 PXR3 readback is **not** a rendering input, APK asset, or emulator
file in this test; only the host-side verifier reads it. The app draws via the native
Vulkan Android swapchain, not via Canvas or image upload from the readback.

- Fixed native Surface buffer: **384×128**, preview of a **1920×640** input where destination
  `(x,y)` samples source `(5x+2,5y+2)`. This is a computed preview, not a 1920×640 display.
- For each of two Surface epochs, load the same source and queue ordinals 1, 2, 3.
  After epoch 1 frame 1, hold the active Surface with no submitted step, copy it again,
  then resume the sequence. Destroy Surface, join native stop, and recreate with a new
  epoch. After epoch 2 starts, explicitly ask old epoch 1 to step and require status `-3`.
  Require `-4` for zero ordinal and frame 2 requested before 1. These are debug QA
  conditions, not real application playback controls or Android OS suspend tests.
- Every PixelCopy is from the Surface into 8-bit sRGB. The reference is the independently
  measured G2 **32×32 center crop** (origin 944,304). Exactly 36 preview pixels overlap it
  at matching source coordinates, per capture. The check uses a preset max error of
  one 8-bit RGB code, distinguishes the deliberately wrong transfer and mirror reference,
  and asserts whole-copy equality for the idle frame and after epoch reset. It makes no
  reference-accuracy claim for pixel positions outside the overlapping lattice.

## Build/run

On the isolated SDK/NDK with API35 x86_64 phone emulator already running in Vulkan mode:

```bash
source "$HOME/code/mpv-madvr/android-port/toolchain/env.sh"
export ADB="$HDR210_ANDROID_TOOLCHAIN/stage/lab-adb"
out="$(mktemp -d)"
./build.sh "$bundle/libhdr210_linked.so" "$out/build"
./run-emulator.sh emulator-5582 "$out/build/linked-surface.apk" \
  "$bundle" "$bundle/SHA256SUMS" "$out/main-default" main default
```

The private caller supplies a frozen bundle containing `libhdr210_linked.so`, `assets/`
with 20 SPIR-V and five profile/config files, `main.hgp` and optionally `fork.hgp`,
and corresponding host-only `main-linux.pxr` / `fork-linux.pxr` G2 witnesses.
Names and SHA-256 are checked; Android inputs are verified again after transfer.
`unorm` requests the native UNORM swapchain branch. The harness installs and removes
only its own package and refuses an existing installation or an unverified target.
The debug key, APK, input blobs, and captures stay outside the repository.

Scope is a three-frame software-fed P010 → HDR210 → SDR preview on the lab emulator.
It does not prove MediaCodec, AHardwareBuffer, platform HDR output, audio, a full player,
physical screen accuracy, a target ARM device, Sony A80K, or sustained throughput.

## Optional compressed-input QA

Pass the G5 native library to `build.sh` with its frozen private n9.1 FFmpeg
libraries as the third argument; the uncompressed G3 invocation stays valid.
The Activity's `encoded_mode` selects the additional JNI entry point:
1 = three-frame uncropped Main10, 2 = six-frame conformance-crop/B-frame Main10.
The harness stages the requested **MP4 only** and immutable renderer assets.
G2 readback remains on the host; it neither feeds the renderer nor ships in
the APK. The APK additionally contains only the pinned libavformat, libavcodec
and libavutil used by this private test app.

```bash
./build.sh "$bundle/libhdr210_linked.so" "$out/build" "$bundle/lib"
./run-encoded-emulator.sh emulator-5582 "$out/build/linked-surface.apk" \
  "$bundle" "$bundle/SHA256SUMS" "$out/padded-default" padded default
```

Encoded validation checks consecutive decoder releases, display-order PTS,
time base, exact visible P010 payload size, explicit conformance crop, EOF,
same-surface idle, complete repeat after recreate, and occurrence/order of
each `DECODE_FEED` before its matching native present. It also checks that the
software frame mapping used no raw spool, that the app has no raw movie file,
and that the rendering path presents its own final image without RGBA readback.
The deliberate QA PixelCopy captures are separate from the render path.
A `wrong-mode` run feeds the small frame fixture to padded mode and must reject
it before presentation or capture.

Color comparison uses the 36 exact raw-source Linux reference lattice sample
positions per capture. The padded test uses an independent six-frame witness
(`padded-linux.pxr`), including the final three frames; the main case uses the
G2 three-frame witness. Both readbacks stay on the host. This uses FFmpeg **software** decoding of the
fixed Main10 fixtures, not Android MediaCodec, hardware decode, or a streaming
playback clock.
