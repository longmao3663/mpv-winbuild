# G6 private Android JNI harness

This is the Java side of the private G6 exact-decoded-input experiment from
`hdr210-gpu/tools/android-hw-codec`. It is not the system playback app, a
public APK, a release, or proof of real HDR output. **Do not upload or
distribute the G6 APK, native library, shaders, profiles, packed frames or
test output.** No recovered assets, test media or key are in this source tree
or in the APK assets section. The local-only APK includes a separately built
ABI-specific JNI experiment; it deliberately has no permissions.

## Gates

- Explicit `vendor` mode accepts the one SHA-pinned synthetic conventional
  HEVC 1920×640 / 24000/1001 Main10/PQ/BT.2020/limited MP4. It uses Android's
  real MediaExtractor and a recognized Main10 vendor hardware MediaCodec with
  advertised color 54, selected by codec name. It configures null decoder
  Surface. The unrelated, fixed 384×128 SurfaceView is owned by Vulkan.
- `getOutputImage` must provide actual P010 Image and three direct plane
  slices. Their positions/limits, strides, actual crop and decoder PTS—not an
  advertised pixel format—are passed to one synchronous native mapped upload
  with exact independent SHA-256. Never convert into a full Java frame in the
  vendor route. Return the Image and codec output slot before any presentation.
- Decode exactly three in-order frames. Commit 1/2 only without EOS. Stage 3
  while its Image lease is live, close it and release the slot, independently
  drain actual decoder EOS and reject extra frames, then commit 3. No tolerant
  8-bit/RGB fallback, FFmpeg, opaque buffer, or synthetic fallback.
- Strict native `-77` is unsupported Vulkan/WSI, not a pass. Bound decode
  queue waits, use a separate PixelCopy handler, and cancel/join the original
  worker when the Surface is destroyed. Keep native start/stage/commit/stop
  serialized on that worker. A failed Surface join is never a clean restart.
- Explicit `synthetic` is independent, x86_64-only QA. It uses three frozen
  packed witnesses as planar direct slices and never opens a MediaCodec. The
  last call passes the proven synthetic file boundary, **not codec EOS**.
  Every frame must match 36 independent Linux sparse sRGB PixelCopy samples
  within one code; six full capture hashes must be identical per ordinal
  across two Surface lifecycles, and differ between the three ordinals.
  These are display-buffer results, not optical HDR or a performance test.

## Local reproduction (isolated lab only)

Use the project's isolated SDK/NDK toolchain, the pre-frozen exact JNI library
for each ABI and a new *private* scratch directory. Build with:

```sh
./build-private.sh x86_64 "$private_native_x86" "$new_private_build_dir"
```

The scripts intentionally fail to build against unpinned binaries. Native
reproduction instructions and the frozen media/reference hashes are in
`hdr210-gpu/tools/android-hw-codec/README.md`. The arm64 build may be checked
locally by substituting `arm64-v8a` and its matching JNI binary; do not send it
to a real device. Android x86_64 API35 with host GPU, usable guest Vulkan and
an isolated emulator ADB port is the compatible lab configuration; the lab
uses no connected physical device. In that lab only:

```sh
ADB="$isolated_adb" ./run-lab.sh emulator-5582 "$private_apk" "$fixture_dir" \
  "$stock_profile_dir" "$window_shader_dir" "$display_reference" "$new_evidence_dir"
```

The script expects and verifies rejection (no vendor Main10/P010 candidate)
in this AVD. It then separately adds verified assets under the debug app's
private directory and checks the explicit synthetic route. Do not turn a
negative/unsupported emulator outcome into a physical-device claim. Remove
the lab APK on completion. The script checks boot state, emulator identity
and guest ABI; it has no physical-device route.

## Recorded lab result

The phone-shaped Android API35 x86_64 AVD rejected the verified vendor
path: `NO_VENDOR_MAIN10_P010`, zero frames staged/presented and no native
start or fallback. The separately and explicitly requested synthetic route
ran two native Vulkan SurfaceView lifecycles and passed six 36-point Linux
reference captures, three distinct full-frame hashes repeated exactly after
recreation, early/final controller outputs, stale/ordinal rejection and
safe retirement. The app did **not** exercise actual MediaCodec Image data or
device EOS; the synthetic file-boundary marker is not a codec EOS marker.

The original driver returned nonzero when the initial parser counted
`G6_NATIVE_STOP` as the native `STOP` token. The corrected token-aware
verifier accepted the identical preserved vendor and synthetic logs; no
application rebuild, rerender or altered evidence was used for that fix.
The private lab APK was removed and the emulator shut down. No physical
device was connected and no package or recovered assets were distributed.
