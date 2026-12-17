#!/usr/bin/env python3
"""Offline signed-content exclusion and synthetic-media audit. Never installs, signs or uploads."""
import array
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import tempfile
import zipfile

here = Path(__file__).resolve().parents[1]
apk = here / "build/outputs/apk/release/phone-release-unsigned.apk"
bt = Path(os.environ["ANDROID_HOME"]) / "build-tools/35.0.0"
def run(*args):
    return subprocess.check_output(args, stderr=subprocess.STDOUT)

def require(value, why):
    if not value:
        raise AssertionError(why)

def verify_media(path):
    info = json.loads(run("ffprobe", "-v", "error", "-show_streams", "-of", "json", path))
    streams = info["streams"]
    video = streams[0]
    if path.name == "av-test.mp4":
        require([s["codec_name"] for s in streams] == ["h264", "aac", "aac", "mov_text"], "SDR streams")
        require(video["nb_frames"] == "384" and video["color_transfer"] == "bt709", "SDR format")
        require([s["tags"]["language"] for s in streams[1:]] == ["eng", "zho", "zho"], "language tags")
        cues = run("ffmpeg", "-v", "error", "-i", path, "-map", "0:s", "-f", "srt", "-").decode()
        require(cues.count("-->") == 3 and "字幕" in cues, "subtitle events")
        for idx, hz in enumerate([440, 880]):
            samples = array.array("f", run("ffmpeg", "-v", "error", "-ss", "1", "-i", path,
                                          "-map", f"0:a:{idx}", "-t", "1", "-ac", "1", "-f", "f32le", "-"))
            crossings = sum(a < 0 <= b for a,b in zip(samples,samples[1:]))
            require(abs(crossings - hz) <= 4 and max(samples) < .15, f"tone {idx}: {crossings}")
        print("PASS SDR: 384 frames BT.709; AAC 440/880 Hz; 3 timed text events")
    else:
        require(len(streams) == 1 and video["codec_name"] == "hevc" and video["profile"] == "Main 10", "HEVC")
        require(video["nb_frames"] == "144" and video["pix_fmt"] == "yuv420p10le", "Main10 frames")
        require(video["color_space"] == "bt2020nc" and video["color_transfer"] == "smpte2084"
                and video["color_primaries"] == "bt2020", "PQ tags")
        print("PASS HDR test: 144 frames HEVC Main10, BT.2020 NC / PQ tags; no claim about display")
    run("ffmpeg", "-v", "error", "-xerror", "-i", path, "-map", "0:v:0", "-f", "null", "-")

with tempfile.TemporaryDirectory() as temp:
    folder = Path(temp)
    run("javac", "-encoding", "UTF-8", "-d", folder, here/"tests/PolicyTest.java",
        here/"src/main/java/dev/hdr210/phone/PlaybackPolicy.java",
        here/"src/main/java/dev/hdr210/phone/BdavStream.java",
        here/"src/main/java/dev/hdr210/phone/BdavPes.java", here/"tests/BdavStreamTest.java")
    print(run("java", "-Xmx48m", "-cp", folder, "dev.hdr210.phone.BdavStreamTest").decode().strip())
    print(run("java", "-cp", folder, "dev.hdr210.phone.PolicyTest").decode().strip())
    with zipfile.ZipFile(apk) as z:
        require(z.testzip() is None and len(z.namelist()) == len(set(z.namelist())), "zip integrity")
        require(set(n for n in z.namelist() if n.startswith("assets/")) ==
                {"assets/av-test.mp4", "assets/pq-test.mp4"}, "unexpected asset")
        require(not any(n.startswith("lib/") or n.lower().endswith((".so",".spv",".bin",".jks",".pem",
                ".keystore",".p12",".hlsl",".glsl",".dxbc",".rsa",".dsa",".ec",".sf")) for n in z.namelist()),
                "unexpected native/protected/identity material")
        dex = b"".join(z.read(n) for n in z.namelist() if re.fullmatch(r"classes\d*\.dex",n))
        for expected in (b"Ldev/hdr210/phone/CinemaActivity;", b"Ldev/hdr210/phone/SessionReport;",
                         b"Landroidx/media3/exoplayer/ExoPlayer;", b"setVideoSurfaceView",
                         b"Ldev/hdr210/phone/BdavMedia;", b"Ldev/hdr210/phone/BdavStream;",
                         b"Ldev/hdr210/phone/BdavPes;", b"bdav_packet_conversion", b"audio_type",
                         b"android.intent.action.OPEN_DOCUMENT", b"android.intent.action.CREATE_DOCUMENT",
                         b"Ldev/hdr210/phone/TrackMenu;", b"Ldev/hdr210/phone/Library;",
                         b"Ldev/hdr210/preview/PreviewActivity;", b"Ldev/hdr210/preview/NativePreview;",
                         b"Ldev/hdr210/preview/NativeHdrPreview;", b"nativeOutputDiagnostic", b"384x216_BT2020_PQ_400nit_preview",
                         b"nativeMetrics", b"nativeEnableControllerPhases", b"nativeControllerPhases",
                         b"action.CREATE_DOCUMENT"):
            require(expected in dex, f"missing {expected}")
        pins = "META-INF/hdr210/preview-pins.tsv"
        require(z.read(pins) == (here/"src/main/resources"/pins).read_bytes(), "immutable preview pins")
        require(len(z.read(pins).splitlines()) == 25, "exact runtime manifest pins")
        new = "META-INF/hdr210/pq-preview-pins.tsv"
        require(z.read(new) == (here/"src/main/resources"/new).read_bytes(), "immutable PQ preview pins")
        pin_names = {line.split(b"\t")[0] for line in z.read(new).splitlines()}
        require(len(pin_names) == 25 and b"MODE1_TONE_LINEAR_WIDE.spv" in pin_names
                and b"PRESENT_LINEAR.spv" in pin_names and b"PQ_WSI_FRAG.spv" in pin_names
                and not pin_names.intersection({b"MODE1_TONE.spv",b"PRESENT_RECOVERED.spv",b"LINKED_WINDOW_FRAG.spv"}),
                "mixed or missing shader pins")
        for n in ("av-test.mp4", "pq-test.mp4"):
            data = z.read("assets/" + n)
            require(data == (here/"src/main/assets"/n).read_bytes(), f"asset changed: {n}")
            path = folder/n
            path.write_bytes(data)
            verify_media(path)
badging = run(bt/"aapt2","dump","badging",apk).decode()
require("package: name='dev.hdr210.phone.preview.dual.g11m2ts' versionCode='106' versionName='1.4.1-g11-m2ts'" in badging and
        "launchable-activity: name='dev.hdr210.phone.CinemaActivity'" in badging and
        "映潮 G11 M2TS" in badging and
        "minSdkVersion:'26'" in badging and "targetSdkVersion:'35'" in badging, "launch or SDK")
tree = run(bt/"aapt2","dump","xmltree",apk,"--file","AndroidManifest.xml").decode()
require("uses-permission" not in tree and "debuggable" not in tree and "E: service" not in tree
        and "E: receiver" not in tree and "E: provider" not in tree and tree.count("E: activity ") == 2, "surface area")
activity_blocks = tree.split("E: activity ")[1:]
private_activity = next(block for block in activity_blocks if '"dev.hdr210.preview.PreviewActivity"' in block)
require(re.search(r":exported\([^)]+\)=false", private_activity) and
        "E: intent-filter" not in private_activity, "preview must not be exported")
for word in ("dev.hdr210.stream1080","dev.hdr210.g8motion","android.intent.action.VIEW",
        "android.intent.action.MAIN","android.intent.category.LAUNCHER",'"content"', '"video/*"',
        '"application/x-mpegts"', '"application/x-m2ts"'):
    require(word in tree, f"missing {word}")
require(re.search(r":allowBackup\([^)]+\)=false", tree) and ":dataExtractionRules" in tree, "private history")
run(bt/"zipalign", "-c","4",apk)
unsigned = subprocess.run([bt/"apksigner","verify",apk],stdout=subprocess.PIPE,stderr=subprocess.STDOUT)
require(unsigned.returncode != 0 and b"Missing META-INF/MANIFEST.MF" in unsigned.stdout and
        b"APK Sig Block 42" not in apk.read_bytes(), "expected unsigned APK")
print("PASS APK: alignment, entry, API26→35, 0 permissions, private preview, 2 exact fixtures, no JNI, no protected assets, no signing block")
print(f"{apk.name} {apk.stat().st_size} B SHA-256 {hashlib.sha256(apk.read_bytes()).hexdigest()}")
