# Private Android SDR Surface smoke

This is an isolated x86_64 debug app, separate from the Media3 phone/TV app. It loads
two readback fixtures from the app's private directory, uploads the untouched final
RGBA16 pixels to a Vulkan image, and presents directly through a fixed-buffer
SurfaceView using `VK_KHR_android_surface` and `VK_KHR_swapchain`. No CPU Canvas or
window screenshot is used to present or score the frame. The copyback is an explicit
`PixelCopy` from that Surface into an 8-bit sRGB bitmap.

## Color contract

The input is full-range RGBA16 UNORM with BT.709 primaries and gamma 2.4 from the
verified SDR offscreen leg. Its RGB values are not sRGB codes. The fragment shader
decodes with `pow(v, 2.4)`. The accepted WSI format must pair RGBA/BGRA8 with
`VK_COLOR_SPACE_SRGB_NONLINEAR_KHR` (no fallback to a different colorspace):

- For an `*_SRGB` attachment, write linear BT.709/sRGB-primary values. The attachment
  encodes sRGB exactly once.
- For an `*_UNORM` attachment, write the exact piecewise sRGB OETF in the fragment
  shader. The attachment stores the resulting codes without encoding again.

Both use the same primaries/white point. The deliberate bad-tag negative control
pretends the gamma-2.4 codes are already sRGB; it must measurably fail the reference
transfer. This branch is only for the synthetic chart in this standalone app.

The reference test checks **all** RGB channels in each copyback with a predetermined
one-code rounding budget at 8 bits. An asymmetric swatch chart covers orientation,
RGB ordering, and samples around the two OETF segments. It also verifies bright/dark
are different and the second bright capture after a Surface destroy/recreate is
byte-identical to the first. It saves raw copyback alongside PNGs.

## Run on the isolated Android lab

Use the existing API35 x86_64 phone emulator with Vulkan explicitly enabled, not a
physical phone or the TV. The harness attests local emulator properties and aborts
if the app package already exists. It installs and then removes only its own app.
The owner starts/stops the AVD independently. Example:

```bash
source "$HOME/code/mpv-madvr/android-port/toolchain/env.sh"
evidence="$HDR210_ANDROID_TOOLCHAIN/evidence"
export ADB="$HDR210_ANDROID_TOOLCHAIN/stage/lab-adb"
build="$(mktemp -d)"
./build.sh "$build/apk"
./run-emulator.sh emulator-5582 "$build/apk/surface-smoke.apk" \
  "$build/evidence" "$evidence/android-same-frame-6cs10b" both
```

`both` tests default selection and forces a second run with a reported UNORM
attachment. `default` only tests automatic selection. A missing requested
format/color pair is a failure, not evidence the other branch was tested.
Original fixture bytes, APKs, debug keys, and captures are intentionally not stored
in this repository. Build uses only the isolated existing JDK17, build-tools
35.0.0, Android API 35, and NDK r27d/glslc. Input extraction rejects unexpected PXR2
hash, size or layout; the app's private staged files are hash-checked before launch.

This is only the **SDR presentation leg** for software-supplied images. It does not
prove live HDR210/Media3 integration, decoder or AHardwareBuffer import, HDR signaling,
physical color or luminance, Sony A80K compatibility, or frame rate.
