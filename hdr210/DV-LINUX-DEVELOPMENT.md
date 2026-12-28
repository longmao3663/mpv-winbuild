# Native Dolby Vision and CB1 Linux development (br_dev_dv)

These are *development* builders, not changes to the production engine lock or
release-publishing workflow. They use caller-supplied isolated directories and
authorized SDKs. No installation into system directories is required.

## Variants and compatibility

| Variant | FFmpeg | libplacebo | Optional algorithm |
| --- | --- | --- | --- |
| Native baseline | 9.1.git, AVCodec/AVFormat 63 | 7.420.0, stock ABI 420 | MADVR HDR210 SDK rebuilt against stock 420 |
| CB1 matched development | 9.1.git, same version, modified metadata layout and packet API | 7.420.0, modified CB1 struct layouts, also SONAME 420 | CB1 core 2.4, native/MADVR retained, Reference explicitly enabled |

Do not mix these variants' binaries, even though their SONAMEs are identical.
The native development lock preserves the independent upstream and generic RPU
fix history; the CB1 lock is for the unified development tree with Reference
disabled by default. Stock-only commit history is retained within the new CB1
FFmpeg history, not represented as an ABI-equivalent library.

Source authorities for the port are the CB1 project's dependency manifest:
CroqueMr/FFmpeg revision 189ee04ca4af58b4dce084dc3828d119aedc862d and
CroqueMr/libplacebo revision ef58dedc46e2e9bceb09afdd72fd75325d862249.
The development variant ports the required extended contracts into the current
upstream revisions, rather than replacing them with the older pinned binaries.
See both JSON locks for exact revisions, submodules and x86-64 ABI receipts.
Retain the upstream licenses and notices. The external HDR210 SDK is a separate,
authorized dependency; the builders never fetch or export its source or binary.

## Building the unified V9 source on Linux

Use `cb1-development.lock.json` for the Linux CB1-enabled application stack.
The source revisions and trees of mpv, libplacebo and CB1 follow the V9
integration; the FFmpeg revision, submodule pins, runtime ABI and Lua/menu
hashes remain unchanged. Stage both the embedded (no Lua) libmpv SDK and the
native worker (CLI/Lua). The application's copy of this public lock must match
byte-for-byte before either SDK is staged; regenerate the consumer's runtime
contract rather than bypassing its source or ABI checks. For the earlier Linux
lock, use the version in this repository at `e9966186`.

The vendored Kodi TV-led bridge, D3D11 carrier and WASAPI endpoint are Windows
paths. They are not dependencies of Linux Native, CB1 or MADVR playback.
Building or playing back on Linux does not qualify physical Windows TV-led
entry, A/V synchronization or HDMI restoration. Keep the stable and stock
profiles separate from this development lock.

## Build

Prerequisites: supported x86_64 Linux development toolchain, Meson/Ninja,
CMake, pkg-config, Vulkan/glslang headers and compiler, GLES/EGL, libva/libdrm,
X11 and Wayland development SDKs, FFmpeg prerequisites, Python 3.
Use system-provided or approved isolated toolchain paths. Resolve the source
checkouts to the exact revisions in the chosen lock, including submodules and
CivetWeb (mpv subproject must use its checked wrapper). Do not allow implicit
downloads from changing upstream HEAD. Set the toolchain's pkg-config, compiler
and runtime search paths before running these commands. If a previous SDK is
in those paths, remove it; the preflight explicitly rejects cross-variant mixes.

Native variant:
```sh
python3 hdr210/build-dv-linux.py --root "$ROOT" --stage deps --jobs 2 --vulkan-sdk "$VULKAN_SDK"
# Build authorized external HDR210 against $ROOT/deps/libplacebo, not an old SDK.
python3 hdr210/build-dv-linux.py --root "$ROOT" --stage mpv --jobs 2 --hdr210-sdk "$MATCHED_HDR210"
python3 hdr210/build-dv-linux.py --root "$ROOT" --stage preflight --hdr210-sdk "$MATCHED_HDR210"
```

CB1 matched variant:
```sh
python3 hdr210/build-cb1-linux.py --root "$ROOT" --stage deps --jobs 2 --vulkan-sdk "$VULKAN_SDK"
python3 hdr210/build-cb1-linux.py --root "$ROOT" --stage core --jobs 2 \
  --stock-ffmpeg-include "$ROOT/deps/ffmpeg/include"
# Build authorized external HDR210 against $ROOT/ports/deps-libplacebo-cb1.
# Its Linux ABI receipt must exactly match the custom provider.
python3 hdr210/build-cb1-linux.py --root "$ROOT" --stage mpv --jobs 2 --hdr210-sdk "$MATCHED_CB1_HDR210"
python3 hdr210/build-cb1-linux.py --root "$ROOT" --stage embedded --jobs 2 --hdr210-sdk "$MATCHED_CB1_HDR210"
python3 hdr210/build-cb1-linux.py --root "$ROOT" --stage preflight --hdr210-sdk "$MATCHED_CB1_HDR210"
```

The scripts' default QA codec profile limits work to the exercised codecs and
demuxers. For production, explicitly configure the full required codec/container
coverage and run all its tests. An optional compiler SDK and rpath-link for the
isolated environment can be supplied to the CB1 builder. If glslang is
provided by an isolated SDK, pass `--compiler-sdk "$COMPILER_SDK"` where
the directory contains `usr/include` and `usr/lib/x86_64-linux-gnu`.
This supplies both linker arguments and the compiler's library search
path for Meson's static library detection. The Vulkan SDK still uses
`--vulkan-sdk "$VULKAN_SDK"`. To resume after FFmpeg was successfully
installed, call `--stage libplacebo` with the same SDK options instead
of rerunning `--stage deps`; cached discovery is refreshed on reconfigure. The core builder
uses explicit port-test qualification; original pinned producer/extraction and
historical native/Basic reference tests remain mandatory for the original
pinned workflow but are not claimed on this newer port. `--run-core-tests`
requests the whole long CB1 matrix, with its hardware/fixture requirements.

Both builds provide mpv and libmpv API 2.7. Preflight uses actual ELF/loader
realpaths and verifies native `dovi_split`, rejects the other variant's ABI,
and checks the CB1 stack's six libplacebo ABI queries, both FFmpeg metadata
producer/consumer markers and the separately rebuilt external SDK receipt.

## Synthetic integration tests

The fixture generator uses public RPU-only test data from the pinned
dovi_tool revision. All coded video pictures are generated locally; audio is
disabled. No movie or soundtrack is fetched. dovi_tool is a development fixture
source, not a runtime Rust dependency.

Set PATH/LD_LIBRARY_PATH/PKG_CONFIG_PATH to the chosen exact validated prefix,
use an explicitly isolated X11/XWayland display, and create caller-approved
scratch directories. A separate local x265-capable encoder is required for
fixture generation (the QA ffmpeg may not include x265). Use `--include-uhd`
for six-frame UHD BL and 1080p EL reference fixtures, including an A/B pair
which differs only in synthetic coded EL.

```sh
python3 hdr210/dv-qa/generate-fixtures.py --dovi-tool "$DOVI_TOOL" \
  --output "$FIXTURES" --encoder-ffmpeg /usr/bin/ffmpeg --include-uhd
bash hdr210/dv-qa/verify-rpu.sh "$MATCHED_FFMPEG" "$FIXTURES" "$RPU_SCRATCH"
python3 hdr210/dv-qa/verify-fixtures.py --mpv "$MATCHED_MPV" \
  --fixtures "$FIXTURES" --scratch "$NATIVE_SCRATCH" --hdr10-source "$LOCAL_SYNTHETIC_HDR10"
```

Native tests distinguish container declarations, decoder metadata, MEL/FEL
layer identity, mapped and actual associated frames, GPU enhancement pass,
seek/flush, deliberate malformed or missing RPU/EL and bounded pairing.
A valid decoder submission is not by itself proof of FEL pixel reconstruction.
HDR210 native compatibility remains separately tested using a real supported
P010 hardware decoder path, including comparison mode.

For a client API entry point, compile `dv-qa/libmpv-smoke.c` using the matched
libmpv includes/library and run it on the synthetic P7 FEL fixture with the
same isolated Vulkan display. It proves initialization, decoded layer
association and seek with actual GPU video output.

## Reference admission and explicit limitations

CB1 Reference is disabled by default. It presently uses the same context's
OpenGL ES 3.1+ native swapchain, original validated AVDOVIMetadata, exact EL
association and CB1's real SDR/HDR10 policy RGB, resolve and commit routines.
MEL NLQ identity and actual FEL residual are distinguished. Successful FEL
requires CB1's own reconstruction receipt, not just a bitstream flag.
Native and MADVR explicitly remain separate mapping modes.

Initial explicit SDR invocation for synthetic content:
```sh
mpv --no-config --load-scripts=no --vo=gpu-next --gpu-api=opengl \
  --gpu-context=x11egl --opengl-es=yes --hwdec=no --audio=no \
  --cb1-reference=sdr --cb1-peak=80 --cb1-assume-gamma22=yes \
  --no-osc --osd-level=0 --sid=no --interpolation=no \
  --geometry=768x432 test-dv.mp4
```

Reference tests require the correctly matched SDK and the same isolated
X11 GLES surface; they read back actual already-committed RGB storage. In
CB1 mode use `--screenshot-format=png --screenshot-tag-colorspace=yes` and
window screenshots. Raw/video/software screenshots and mismatched formats
are explicitly rejected instead of silently saving native pixels. PQ10
capture requires true packed 10-bit readback and a lossless 16-bit PNG
representation; no 8-bit truncation or reinterpretation is allowed.

```sh
python3 hdr210/dv-qa/verify-cb1-fixtures.py --mpv "$MATCHED_CPLAYER" \
  --fixtures "$FIXTURES" --scratch "$CB1_SCRATCH"
```

The public profile5.bin RPU maps luma to zero and chroma to neutral,
so that synthetic P5 fixture is expected to be black. Non-degenerate P8.1,
P8.4 and UHD P7 MEL/FEL fixtures must produce nonuniform committed output.
FEL pixel A/B uses exactly the same BL/RPU, hashes those NALs, and changes
only the generated EL. It is evidence of residual influence, not certification
of reference picture quality on real mastered movie content.

The explicit Gamma 2.2 assumption admits an uncalibrated sRGB-labelled
surface for this development case; it is not physical display calibration.
Do not treat the CB1 MASTER packed Dolby Vision transport as ordinary RGB
HDR. The HDR10 Expert entry checks actual PQ/BT.2020 negotiation, at least
10 bits, calibrated target profile and matching backend metadata. It rejects
the virtual SDR display. Linux TV-led HDMI output is not implemented and does
not claim metadata tunnel signalling. Physical HDR/TV-led and real independent
disc dual-track/hardware FEL playback, 4K real-time throughput, and complete
OSD/GUI/IPC/lifecycle qualification remain separate acceptance gates.

No release or remote publication is performed by these builders.

### Pinned Linux development integration

`cb1-development.lock.json` is the public build contract for the current
Linux DV integration, including exact public commits and trees, submodule
commits, QA FFmpeg options digest, API/ABI and portable asset hashes. The
application vendors this file verbatim and locks the separately authorized
HDR210 source privately; do not add private source identifiers or SDK payloads
to this public repository.

With the approved root and dependency environment from the preceding
instructions, use `build-cb1-linux.py --stage mpv` for the standalone worker
and `--stage embedded` for the separate no-cplayer/no-Lua libmpv SDK. Both
use the same pinned dependency prefixes. The application owns staging,
separate runtime integrity checks, and experimental portable packaging.
This is still a **QA codec profile**; preflight is not authorization to
publish binaries or evidence for physical HDR/TV-led/real-time 4K.
