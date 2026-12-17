# Optional AC-3 software decoder for the Android phone compatibility path

This isolated build does not modify the application, bundle any video, or publish
artifacts. It is for a BDAV/TS path that already exposes a clean `audio/ac3` track.
The synthetic probe is six-channel (5.1 side), 48 kHz AC-3 at 384 kbit/s. That
matches the transport parameters of the companion track investigated here without
using the film sample in the test.

## What is different from transport normalization?

1. The transport layer strips BDAV's 4-byte prefixes and exposes the validated
   AC-3 companion PES as a separate, correctly signaled audio track.
2. Media3 tries OS codecs or an already-supported passthrough sink first.
   `setEnableDecoderFallback(true)` alone does not add an AC-3 decoder.
3. Optionally use the Media3 FFmpeg renderer *after* the OS renderer. It decodes
   supported AC-3 frames to PCM with the platform's ordinary AudioSink and uses
   the same ExoPlayer clock, seek flush, focus, audio attributes and playback
   controls. This is not an Atmos or TrueHD path and has no E-AC-3 support.

The [Android format table](https://developer.android.com/media/platform/supported-formats)
does not guarantee a platform AC-3 decoder. The
[Media3 1.6.1 extension documentation](https://raw.githubusercontent.com/androidx/media/839c4a90f2ab36e48be73e1b5e907f3283dce72e/libraries/decoder_ffmpeg/README.md)
explains the local FFmpeg build and MediaCodec-first renderer order.

## Reproducible local build

From an available Ubuntu development checkout, use NDK 27.3.13750724, FFmpeg
`n9.1` commit `74e4393595cf2b5857f0da925c4e0dd74ea306e5` (clean working tree),
and the Media3 Java/JNI source pinned to `1.6.1` commit
`839c4a90f2ab36e48be73e1b5e907f3283dce72e`. The script builds with one worker and
does not mutate FFmpeg. Native client uses API 26. x86_64 is for emulator testing;
arm64-v8a is for the Honor phone.

```bash
android/phone/compat-ac3/build-ac3-only.sh "$FFMPEG_SRC" "$NDK" x86_64 "$OUT_X86"
android/phone/compat-ac3/build-ac3-only.sh "$FFMPEG_SRC" "$NDK" arm64-v8a "$OUT_ARM"
```

`runtime/` consists of `libffmpegJNI.so` and the three separately shared
`libavcodec_hdr210_ac3.so`, `libavutil_hdr210_ac3.so`, and
`libswresample_hdr210_ac3.so`. The FFmpeg library name suffix avoids binding to
another libavcodec in the same process. No demuxers, filters, encoders, other
decoders, network, GPL or nonfree dependencies were requested. Verify
`metadata/config_components.h`, exact code versions, SHA-256 and 16 KiB LOAD
alignment in `metadata/`. The build fails unless exactly one FFmpeg decoder,
AC-3, is enabled.

## Integration handoff (not enabled unconditionally)

Stage the pristine Media3 extension Java sources from
`metadata/Ffmpeg{AudioRenderer,AudioDecoder,DecoderException,Library}.java` under
`androidx/media3/decoder/ffmpeg/` as an opt-in build source set. Stage only selected
ABI directories under an opt-in JNI source set. Include native and Java portions
together, and keep the relevant Media3 classes and JNI methods if minification is
enabled (reflection through `DefaultRenderersFactory`). Match FFmpeg libraries
all from one build; do not mix ABI outputs. Keep
`new DefaultRenderersFactory(context).setEnableDecoderFallback(true)`; only when
the extension is bundled call
`setExtensionRendererMode(DefaultRenderersFactory.EXTENSION_RENDERER_MODE_ON)`.
Use mode ON, not PREFER, so supported platform implementations keep priority.
Keep this choice orthogonal to the BDAV normalization policy and HDR210 graph.

The FFmpeg libraries are dynamic and built in LGPL-2.1-or-later mode. For any
distribution, preserve applicable notices, provide complete corresponding
FFmpeg source and build/replacement instructions, and check separate codec and
product distribution requirements. Media3 extension Java/JNI is Apache-2.0.
Nothing in this isolated prototype authorizes packaging or publication.

Keep the checked-in `compat-ac3/java/.../package-info.java` in the same opt-in
source set as the four pinned Java files. It explicitly acknowledges Media3's
unstable API marker only in the FFmpeg extension package, without editing the
upstream source hashes or suppressing lint checks elsewhere.

## Testing

Supply `test/probe-avd.sh emulator-PORT FFMPEG_BUILD_OUT JAR_DIR` with already
running API 35 emulator and the matching Media3 runtime jars (1.6.1 common,
decoder, exoplayer, datasource, extractor, database, container) plus its Guava
Android, failureaccess, annotation, checker-qual and Kotlin standard library JARs. The script does not launch AVD,
install apps or navigate UI. It runs an AAC positive-control platform list and
then exercises the actual Media3 `FfmpegAudioDecoder` JNI for synthetic 5.1 AC-3,
checking ordered PTS, per-frame PCM16 payload size, nonzero output and EOS.
Validate physical Honor output and Media3 selection separately: the probe does not
test audible Android playback, HDMI passthrough, full-path seeking, HDR210,
or Atmos.

## G11 M2TS application opt-in

The Java-only phone build still includes no FFmpeg. The application enables
Media3 extension mode ON only for a staged build. `stage.py` reads a fresh
`build-ac3-only.sh` output, pins the four Media3 Java classes, JNI source and
licenses, checks the ABI, 16 KiB LOAD alignment, dynamic imports, configuration
and SHA256 set. Use a separate source set outside the repository, one ABI per
build. Do not add unreviewed files or use another architecture's staging area.

```sh
# From android/, emulator only (no private SDR/PQ libraries)
python3 -B phone/compat-ac3/stage.py "$OUT_X86" "$NDK_LLVM_BIN" x86_64 "$AC3_STAGE_X86"
gradle --offline --max-workers=1 -PbdavAc3Dir="$AC3_STAGE_X86" :phone:assembleRelease
python3 -B phone/compat-ac3/verify.py \
  phone/build/outputs/apk/release/phone-release-unsigned.apk \
  "$AC3_STAGE_X86" "$ANDROID_HOME/build-tools/35.0.0"

# Owner-local ARM64 build only. Existing validated SDR/PQ input snapshot required.
phone/tests/prepare-g11-owner-unsigned.sh "$OLD_PRIVATE_MAIN" "$SK24_SO" \
  "$NDK_LLVM_BIN" "$NEW_OUT" "$OUT_ARM"
```

The owner build checks an independent no-SDK release first. Its private archive
requires the prior 50 pinned private assets and two private libraries, plus the
exact four AC-3 ELF files and license/version notices in
`META-INF/yingchao-ac3/` if the optional argument is supplied. Keep the
corresponding source checkouts, command and manifests with the local build
evidence. This is not a public distribution workflow.

To rebuild or replace the dynamically linked LGPL portion, obtain FFmpeg from
`https://git.ffmpeg.org/ffmpeg.git` at the commit specified above, rebuild
the shared objects with the supplied script and the matching ABI, then stage
the new output and reassemble the application. The per-build native SHA manifest
is regenerated by that process. No FFmpeg source is linked statically into the
application, there is no playback-time restriction on replacement FFmpeg builds,
and the owner must separately sign any installable development package. The
Apache-licensed upstream extension sources are pinned to the specified Media3
revision. This procedure does not convey rights to redistribute private HDR210
inputs or any test media.
