# Windows source-built libbluray QA

The native source build uses the selected libbluray Git revision and exact
`contrib/libudfread` gitlink. It requires both checkouts clean with no
skip-worktree/assume-unchanged entries; Meson must compile the nested static
provider (`--force-fallback-for=libudfread --wrap-mode=nodownload`). The UCRT
freetype and libxml2 dependencies are provisioned externally. BD-J JARs
are intentionally not built by this QA route; do not infer menu or Java
support. No disc decryption or display output is involved.

The build preserves the Windows `libbluray-4.dll` soname; `libbluray.pc`
is prepended for both the FFmpeg configure and the native downstream build.
The exact DLL, import library, headers, pc file and libudfread static archive are
hashed in the native receipt. `windows_bluray.py --verify-stage` verifies that
the staged FFmpeg provider actually loads the staged 1.5.2 DLL. The optical
fixture is original synthetic MPEG2, one title/play item/view, no AACS/BD+.
Run it only with null audio/video/display output.

```powershell
python -B -m unittest test_windows_bluray -v
python -B windows_bluray.py --verify-stage <native-stage>
python -B test_windows_bluray.py --fixture <new-empty-fixture-root> <ffmpeg.exe>
ffmpeg -nostdin -playlist 1 -i bluray:<fixture-root> -frames:v 24 -f null -
```

The minimal fixture uses 181 seconds of generated media to satisfy the
existing FFmpeg bluray demuxer minimum playlist length. It proves prefix
decoding, not a seek index, full title compliance or commercial Blu-ray
playback. Real disc, BD-J, interactive playback and HDMI remain separate
acceptance tests.

Local smoke on Windows: libbluray 1.5.2/embedded libudfread 1.2.0 built
successfully (79 compile/install targets, reused UCRT third-party binaries).
The prior 1.5.0 DLL and source-built 1.5.2 DLL had the same 108 PE named
exports. The new bd_info/ bd_list_titles opened the authored unencrypted
directory (one HDMV title, one playlist, one chapter, one clip, no AACS/BD+).
A prior source-built FFmpeg using this replacement libbluray DLL decoded
24 MPEG2 frames of the generated title to null output with return code 0.
This is migration compatibility evidence, not a substitute for the full
current-job FFmpeg/mpv/Flutter verification.
