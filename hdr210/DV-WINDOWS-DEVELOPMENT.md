# Windows DV development stack (opt-in)

This is a separate experimental Windows x64/UCRT profile for the modified
Dolby Vision metadata/render ABI. It does **not** replace the existing
Windows standalone or application SDK build profile. Do not feed these
libraries to a stock 7.420 consumer: a matching DLL basename is insufficient.

## Source and build contract

The source commits, decoder ABI versions, library markers, and profile are
recorded in `windows-dv-development.lock.json`. The public native mpv,
FFmpeg and libplacebo commits are development pins; if a pin is not reachable
from the public development branch yet, obtain the authorized exact checkout
before attempting the build. The existing Linux CB1 lock records the common
libplacebo submodule revisions. Check them independently; do not auto-update
submodules, merge arbitrary upstream changes, or substitute provider builds.

Use a dedicated, user-approved Windows workspace, one MSYS2 UCRT x86_64 GCC
16.2.0 toolchain, Meson 1.12.1, Ninja, Python 3.14, and standard development
dependencies in isolated prefixes. Use the full installed compiler tool
directory for gcc/g++, gcc-ar, windres and strip (copying the tool executables
alone loses compiler plugins). Choose a native Meson machine file with
absolute paths for those tools, Python and pkgconf. Explicitly set
`PKG_CONFIG_LIBDIR` and `PKG_CONFIG_PATH` to the selected prefixes; do not
let installed stock FFmpeg or libplacebo win the search order. Before running
the build, set process-local PATH to the selected runtime prefixes ahead of
generic tools. Keep global environment and installed software unchanged.

1. Build the pinned libplacebo plus pinned submodules:
   ```text
   meson setup <lp-build> <lp-src> --native-file <native.ini> --prefix <lp-prefix> --bindir bin --libdir lib --buildtype=release --wrap-mode=nodownload -Ddefault_library=shared -Dtests=true -Ddemos=false -Dglslang=disabled -Dunwind=disabled -Dvulkan=enabled -Dd3d11=enabled -Dopengl=enabled -Dvk-proc-addr=enabled -Dgl-proc-addr=enabled -Dshaderc=enabled -Dlcms=enabled -Ddovi=enabled -Dlibdovi=enabled -Dxxhash=enabled
   meson compile -C <lp-build>
   meson test -C <lp-build>
   meson install -C <lp-build>
   ```
   Install the exact pinned Vulkan headers. All six CB1 ABI markers must equal
   the lock, not merely be nonzero.
2. Build pinned FFmpeg with the shared-library configuration and selected
   libplacebo headers/import library. This was the tested Windows configure
   option set (replace prefixes, use MSYS2 UCRT bash and correct pkgconf):
   ```text
   configure --prefix=<ff-prefix> --pkg-config=<pkgconf> --target-os=mingw32 --arch=x86_64 --cc=gcc --cxx=g++ --disable-debug --disable-doc --disable-stripping --disable-static --enable-shared --enable-pic --enable-runtime-cpudetect --enable-gpl --enable-version3 --enable-dxva2 --enable-d3d11va --enable-d3d12va --enable-gmp --enable-gnutls --enable-iconv --enable-libaom --enable-libass --enable-libbluray --enable-libdav1d --enable-libfontconfig --enable-libfreetype --enable-libfribidi --enable-libgme --enable-libgsm --enable-libharfbuzz --enable-libjxl --enable-libmodplug --enable-libmp3lame --enable-libopencore_amrnb --enable-libopencore_amrwb --enable-libopenjpeg --enable-libopus --enable-librtmp --enable-libssh --enable-libsoxr --enable-libspeex --enable-libsrt --enable-libtheora --enable-libvidstab --enable-libvorbis --enable-libx264 --enable-libx265 --enable-libxvid --enable-libvpx --enable-libwebp --enable-libxml2 --enable-libzimg --enable-libzvbi --enable-openal --enable-swresample --enable-vulkan --enable-zlib --enable-libvpl --enable-liblc3 --enable-libplacebo --enable-librav1e --enable-librsvg --enable-libsvtav1 --enable-whisper
   make
   make install
   ```
   Both FFmpeg producer/consumer ABI markers are mandatory; confirm the HEVC
   decoder, D3D11VA and `dovi_split` filter. Shared codec support and dependency
   packages must be supplied by the operator. This document is not a
   complete package-manager environment lock; exact third-party package
   versions, generated binaries and hashes are separately recorded in the
   local build receipt and SDK manifest.
3. Obtain the caller-authorized HDR210 SDK source separately. Rebuild it with
   the exact modified libplacebo headers/DLL, D3D11 and Vulkan enabled,
   using the pinned DXC and validated SPIR-V tools. Test shader embedding,
   SDK exports, actual D3D11 shader creation and SPIR-V validation. It must
   expose a runtime libplacebo layout receipt equal to the lock. **Never
   substitute, fetch, or publish a private source/SDK as part of this public
   profile.** The caller's external application engine lock records the exact
   permitted SDK revision.
4. Build the pinned Lua 5.2.4 static library from the verified archive,
   supply its pkg-config metadata, and the CivetWeb wrap at its pinned commit.
   Windows application and standalone player retain Lua; a Linux offscreen
   no-Lua profile is not suitable for Windows windowed mpv.
5. Compile mpv and libmpv together from the pinned native source:
   ```text
   meson setup <mpv-build> <mpv-src> --native-file <native.ini> --wrap-mode=nodownload --buildtype=release -Dgpl=true -Dlibmpv=true -Dcplayer=true -Ddefault_library=shared -Dtests=true -Dlua=lua52 -Dd3d11=enabled -Dd3d-hwaccel=enabled -Dvulkan=enabled -Dgl=enabled -Dhdr210=enabled -Dhdr210-sdk=<authorized-hdr210-prefix> -Dcb1-adapter=disabled -Dcb1-native-stack=enabled -Dmanpage-build=disabled -Dhtml-build=disabled -Dpdf-build=disabled
   ninja -C <mpv-build> mpv.exe mpv.com libmpv-2.dll
   meson test -C <mpv-build> --print-errorlogs
   ```
   The native ABI gate and normal HDR210 are enabled; CB1 Reference rendering
   and TV-led are **not** enabled by this profile.
6. Create a matched application SDK containing the actual `libmpv-2.dll`,
   `libmadvr.dll`, new `ffprobe.exe`, their recursively resolved x64 runtime
   DLL closure from these prefixes, the MinGW/MSVC import libraries, public
   headers and license notices. Use the current canonical standalone
   profile for the separate CLI bundle. Record exact source/engine-lock
   hashes, runtime dependency commits, ABI profile/features, and an exact
   relative filename-to-SHA256 inventory in each manifest.
   Do not use a prior player distribution as a fallback dependency source.

## Actual verification

Run the separate preflight (Python 3.12 or newer) against the staged SDK and
the caller-supplied matching application lock:
```text
python -B hdr210/check-dv-windows.py --profile native --sdk <sdk-dir> --engine-lock <engine-lock.json>
```

This checks the complete file inventory and x64 architecture, the source
pins and features in the manifest, then loads the **actual** DLLs from the
SDK (verifies loaded module filenames), checks both FFmpeg and all libplacebo
and HDR210 markers, creates/initializes libmpv API 2.7 with app-compatible
labels, and runs the packaged ffprobe for its version and dovi_split.

The Windows native development run actually passed 44/44 mpv Meson tests,
4/4 HDR210 SDK tests, the positive staged SDK preflight, and two isolated
negative tests replacing either stock FFmpeg producer or consumer DLL
(failed closed at loading). Actual platform playback validation is a
separate requirement. This preflight does not certify image fidelity,
physical HDR/TV-led, real-time 4K, or permission to redistribute the SDK.
Never treat an unsupported mode as successful just because the dependencies
load.

This is a verified **manual build sequence and automated SDK preflight**,
not a tested end-to-end one-command Windows builder yet; the existing
`windows_sdk_420.py` stock profile deliberately remains unchanged.

## Separate CB1 staged SDR candidate

The Windows adapter is not the Linux GLES Master Reference path. It
reuses the CB1 original *default staged SDR* reconstruction and resolve
on the D3D11 device, including actual FEL when correctly paired. The
option is named `cb1-reference` for host compatibility; it must not be
advertised as full Master Reference, Expert HDR10, Dolby-certified, or
TV-led output. The validated scope is software decode, 80-nit BT.709
gamma 2.2, the admitted 8-bit SDR output, full-raster matching aspect
ratio, no interpolation/ICC/LUT/overlays, and no simultaneous MADVR.
Missing required FEL is rejected, not silently downgraded.

Use the same runtime and tools described above. In the exact CB1 checkout
use the separate build (no GLES/VA/DRM):
```text
cmake -S <cb1-src>/adapters/windows-sdr -B <cb1-build> -G Ninja -DCMAKE_C_COMPILER=<ucrt-gcc> -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=<cb1-prefix>
cmake --build <cb1-build>
cmake --install <cb1-build> --prefix <cb1-prefix>
```
Add the installed CB1 static library pkg-config directory ahead of
unrelated providers. Re-run the native mpv configuration using the
CB1-profile exact mpv source, adding `-Dcb1-d3d11-adapter=enabled`
(keep `-Dcb1-adapter=disabled -Dcb1-native-stack=enabled`). The installed
CB1 static archive and license notices must match the selected source pin;
the manifest records their actual source revision and archive SHA-256.
Stage to a **different** SDK and standalone directory; never overwrite
the native development package.

When the matching app lock has enabled the CB1 staged SDR feature and
records the exact CB1 source revision, check the candidate:
```text
python -B hdr210/check-dv-windows.py --profile cb1-d3d11-sdr --sdk <cb1-sdk-dir> --engine-lock <cb1-engine-lock.json>
```
This proves the new option can be selected and restored to `off`, but the
separate actual D3D11 present/seek, MEL/FEL selection and rejection tests
are still required. A source or runtime provider mismatch is a hard error.

## Layered-native guard profile

The separate `cb1-d3d11-layered` pin keeps a real demux layer group native
unless the independently admitted CB1 SDR route is explicitly selected.
Track-level layer provenance remains authoritative even when the first BL
frame has no Dolby configuration or RPU and after seeking. The standalone
Lua preserves the requested setting, publishes actual native fallback,
and does not prearm managed HDR10 passthrough for a layered group; the
engine also independently rejects managed HDR210 output for that group.
Next ordinary HDR10 and explicit non-layered P5 retain their normal paths.
Use the same build sequence and matching external lock, not an old SDK
with a changed manifest. Verify the actual staged engine with
`check-dv-windows.py --profile cb1-d3d11-layered`. The source-policy mock
can be independently repeated with `test_layered_dv_policy.py --lua
<lua-5.2-exe> --work-dir <approved-existing-dir> --mpv-script
<actual-mpv-hdr210.lua> --mpv-menu <actual-menu.json>`.
This profile's preflight does not replace real playback validation.
