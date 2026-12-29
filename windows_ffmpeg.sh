#!/usr/bin/env bash
# Workspace-owned MSYS2 build, no downloads, runs outside source checkout.
set -euo pipefail
export PATH=/usr/bin:"$PATH"
src=$(cygpath -au "$1")
dest=$(cygpath -am "$2")
dep=$(cygpath -am "$3")
pl=$(cygpath -am "$4")
ccdir=$(cygpath -au "$5")
make_exe=$(cygpath -au "$6")
nasmdir=$(cygpath -au "$7")
jobs="$8"
bluray=""
if [[ $# -ge 9 && -n "$9" ]]; then bluray=$(cygpath -am "$9"); fi
export PATH="$ccdir:/usr/bin:$(dirname "$make_exe"):$(cygpath -au "$pl/bin"):$(cygpath -au "$dep/bin"):$nasmdir"
export PKG_CONFIG_PATH="$pl/lib/pkgconfig;$dep/lib/pkgconfig"
if [[ -n "$bluray" ]]; then
    export PATH="$(cygpath -au "$bluray/bin"):$PATH"
    export PKG_CONFIG_PATH="$bluray/lib/pkgconfig;$PKG_CONFIG_PATH"
fi
export PKG_CONFIG_LIBDIR="$PKG_CONFIG_PATH"
if [[ -n "$bluray" ]]; then
    pc="$(cygpath -au "$dep/bin/pkgconf.exe")"
    [[ "$("$pc" --modversion libbluray)" == 1.5.2 ]]
    [[ "$("$pc" --variable=pcfiledir libbluray)" == "$bluray/lib/pkgconfig" ]]
fi
export LC_ALL=C
cc=gcc
cxx=g++
if [[ -n "${10:-}" ]]; then
    cache_bin=$(cygpath -au "${10}")
    # The provisioned ccache may share a directory with another GCC.
    # Invoke ccache by its chosen absolute tool path; resolve gcc/g++ only
    # from the configured UCRT64 toolchain before any cache tool directory.
    [[ -x "$cache_bin" && "$cache_bin" != *" "* ]] || { echo "FFmpeg cache executable/path unavailable" >&2; exit 1; }
    export PATH="$ccdir:/usr/bin:$PATH"
    [[ "$(cygpath -am "$(command -v gcc.exe)")" == "$(cygpath -am "$ccdir/gcc.exe")" ]] || { echo "FFmpeg compiler differs from receipt" >&2; exit 1; }
    [[ "$(cygpath -am "$(command -v g++.exe)")" == "$(cygpath -am "$ccdir/g++.exe")" ]] || { echo "FFmpeg C++ compiler differs from receipt" >&2; exit 1; }
    cc="$cache_bin gcc"
    cxx="$cache_bin g++"
fi
# The workspace lock serializes native stages, but GNU make can still
# start more than one large DLL/executable link. POSIX flock on the actual
# generation-local file serializes every target LD invocation (also when
# make uses more than two compile workers). The lock disappears on crash.
link_lock="$(cygpath -au "$PWD")/.yu-ffmpeg-link.lock"
[[ "$link_lock" != *" "* && -x /usr/bin/flock.exe ]] || { echo "Serial link tool/path unavailable" >&2; exit 1; }
args=(--target-os=mingw32 --arch=x86_64 "--cc=$cc" "--cxx=$cxx"
 "--ld=/usr/bin/flock -x -w 900 $link_lock gcc"
 --disable-debug --disable-doc --disable-stripping --disable-static --enable-shared
 --enable-pic --enable-runtime-cpudetect --enable-gpl --enable-version3
 --enable-dxva2 --enable-d3d11va --enable-d3d12va --enable-gmp --enable-gnutls
 --enable-iconv --enable-libaom --enable-libass --enable-libbluray --enable-libdav1d
 --enable-libfontconfig --enable-libfreetype --enable-libfribidi --enable-libgme
 --enable-libgsm --enable-libharfbuzz --enable-libjxl --enable-libmodplug
 --enable-libmp3lame --enable-libopencore_amrnb --enable-libopencore_amrwb
 --enable-libopenjpeg --enable-libopus --enable-librtmp --enable-libssh
 --enable-libsoxr --enable-libspeex --enable-libsrt --enable-libtheora --enable-libvidstab
 --enable-libvorbis --enable-libx264 --enable-libx265 --enable-libxvid --enable-libvpx
 --enable-libwebp --enable-libxml2 --enable-libzimg --enable-libzvbi --enable-openal
 --enable-swresample --enable-vulkan --enable-zlib --enable-libvpl --enable-liblc3
 --enable-libplacebo --enable-librav1e --enable-librsvg --enable-libsvtav1 --enable-whisper)
mode="${11:-clean}"
[[ "$mode" == clean || "$mode" == configure-only || "$mode" == skip-configure ]]
if [[ "$mode" != skip-configure ]]; then
bash "$src/configure" "--prefix=$dest" "--pkg-config=$(cygpath -au "$dep/bin/pkgconf.exe")" \
 "--extra-cflags=${bluray:+-I$bluray/include }-I$pl/include -I$dep/include" "--extra-ldflags=${bluray:+-L$bluray/lib }-L$pl/lib -L$dep/lib" "--logfile=config.log" "${args[@]}"
fi
[[ "$mode" != configure-only ]] || exit 0
# FFmpeg common.mak derives LDXX from CXX rather than an --ldxx option.
# Apply the same lock to C++ link invocations without serializing C++ compilation.
ldxx="LDXX=/usr/bin/flock -x -w 900 $link_lock g++"
"$make_exe" "-j$jobs" "$ldxx"
"$make_exe" install "$ldxx"
