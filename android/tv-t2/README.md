# T2 Android decoder / P010 diagnostic

An isolated, framework-only lab APK (min API 31). It uses synthetic, non-DRM,
video-only fixtures. It does not run HDR210, contain madVR assets, request
network/storage permissions, or change device settings. It does not measure
4K throughput or physical HDR; no external decoder payloads are accepted.

| Mode | Source and output | What qualifies as pass |
|---|---|---|
| `surface-sdr` | Bundled 720p24 AVC SDR, native `SurfaceView`, software acceptable | 48 decoded frames to EOS; ≥3 ordered rendered callbacks |
| `surface-main10` | Bundled conventional 1080p24 HEVC Main10 HDR10, vendor hardware codec and native `SurfaceView` | 72 decoded frames to EOS; ≥3 ordered rendered callbacks. This is a system playback baseline, not proof of HDR signal/luminance |
| `direct-p010` | API ≥33, vendor hardware Main10 candidate advertises color format 54; request 54 with **null** Surface and read actual `getOutputImage` | First three frames equal Linux-decoded golden bytes and PTS; a byte-buffer format or capability alone cannot pass |
| `reader-p010` | API ≥31 experiment, typed `ImageReader(YCBCR_P010, CPU_READ_OFTEN, maxImages=3)` provides decoder Surface | Same three-frame gate through `acquireNextImage` only; does not set color 54, call `getOutputImage`, or inspect opaque AHBs |

The two exact modes verify actual image format, valid crop and plane
limits/strides, low 6 padding bits, noncollapsed fractional 10-bit codes,
monotonic order and PTS within one microsecond of the baked oracle. Hashes
cover every visible word (tightly packed LE Y followed by interleaved Cb/Cr),
and separately Y and UV for attribution. Decoder output/Image buffers are
returned promptly. Logs distinguish unsupported API, no eligible decoder,
wrong image/layout/precision, mismatched oracle, timeout, and cleanup failure.
An explicitly requested `codec` name never falls back to another component.

The fixture oracle derives from independent Linux libavcodec decoding of
the *compressed* Main10 file, not the pre-encode master. SHA-256:

- `hdr10-main10.mp4`: `058950b6c4264a1d023e59999a69ab9864b5d91a0d8f31361c1362a995efd7f8`
- `p010-oracle.json`: `021fa76dd240acc81108a7869b93135ca465dd7c10195ede7f9bc2072f552130`
- `sdr-avc.mp4`: `dc1435d290c13a7c4de3794a7aa4c53ee21394e004dbe19e8cf81e5eb4b793a3`

## Build / emulator

With JDK 17, Gradle 8.11.1, AGP 8.9.3, Android API 35 and build-tools 35.0.0:

```sh
gradle --no-daemon assembleDebug
ADB=/path/to/isolated-adb scripts/run-avd.sh emulator-5582 \
  build/outputs/apk/debug/Android-T2-Decode-Probe-debug.apk /tmp/empty-t2-evidence
```

The script is restricted to a booted Android Emulator and the probe package.
It tests the SDR positive control and, on the lab AVD without a vendor Main10
P010 candidate, the explicit API33 no-candidate path. It does not test native
Main10 output, exercise a true P010 image, or establish Sony/HONOR hardware
capabilities. No physical device is operated by this script.
