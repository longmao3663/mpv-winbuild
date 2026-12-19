#!/usr/bin/env bash
# Called only by windows_runtime_420.py with clean, isolated paths.
set -euo pipefail
# A --noprofile --norc MSYS2 launch inherits a Windows PATH.
export PATH="/usr/bin:$PATH"
run=$(cygpath -au "$1")
source_dir=$(cygpath -au "$2")
prefix=$(cygpath -au "$3")
compiler=$(cygpath -au "$4")
jobs=$5
helper=$(cd "$(dirname "$0")" && pwd)
prefix_w=$(cygpath -am "$prefix")
extra="$run/ffmpeg-deps/ucrt64"
extra_w=$(cygpath -am "$extra")
export PATH="$run/msys-tools/usr/bin:$compiler:$prefix/bin:/usr/bin:$PATH"
export PKG_CONFIG_LIBDIR="$prefix_w/lib/pkgconfig;$extra_w/lib/pkgconfig"
export PKG_CONFIG_PATH="" PKG_CONFIG_ALLOW_SYSTEM_CFLAGS=1 PKG_CONFIG_ALLOW_SYSTEM_LIBS=1
unset INCLUDE LIB LIBPATH
for cmd in cmp gcc git make nasm pkgconf; do
    command -v "$cmd" || { echo "Build tool not found: $cmd" >&2; exit 2; }
done
[[ "$(pkgconf --modversion libplacebo)" == 7.420.0 ]]
[[ ! -e "$prefix/bin/libplacebo-387.dll" ]]
mkdir "$run/ffmpeg-build"
cd "$run/ffmpeg-build"
mapfile -t flags < "$helper/ffmpeg-flags.txt"
for i in "${!flags[@]}"; do flags[i]=${flags[i]%$'\r'}; done
"$source_dir/configure" --prefix="$prefix_w" --pkg-config=pkgconf \
    "--extra-cflags=-I$extra_w/include -I$prefix_w/include" \
    "--extra-ldflags=-L$prefix_w/lib" "${flags[@]}" > "$run/ffmpeg-configure.log" 2>&1
make -j "$jobs" > "$run/ffmpeg-build.log" 2>&1
make install > "$run/ffmpeg-install.log" 2>&1
for dll in avcodec-63 avdevice-63 avfilter-12 avformat-63 avutil-61 swresample-7 swscale-10; do
    [[ -f "$prefix/bin/$dll.dll" ]]
done
"$prefix/bin/ffmpeg.exe" -version
