#!/usr/bin/env python3
"""Build public synthetic variants and exercise the exact Java HEVC/P010/cadence gates."""
import json
from pathlib import Path
import re
import subprocess
import tempfile

here = Path(__file__).resolve().parent
def run(*args):
    return subprocess.check_output(args, stderr=subprocess.STDOUT)
def generate(q, name, rate, format_):
    dst = q / (name + ".mp4")
    run("ffmpeg","-v","error","-f","lavfi","-i",f"color=0x124568:size=1920x1080:rate={rate}",
               "-an","-frames:v","56","-pix_fmt",format_,"-c:v","libx265","-threads","2",
               "-preset","ultrafast","-x265-params","pools=none:frame-threads=1:keyint=24:bframes=3:log-level=error",
               "-color_trc","smpte2084","-colorspace","bt2020nc","-color_primaries","bt2020",
               "-color_range","tv","-tag:v","hvc1",dst)
    info=json.loads(run("ffprobe","-v","error","-show_entries",
        "stream=extradata,profile,pix_fmt,r_frame_rate,color_transfer","-show_data","-of","json",dst))["streams"][0]
    data = bytearray()
    for line in info["extradata"].splitlines():
        if ":" not in line: continue
        data.extend(bytes.fromhex(line.split(":",1)[1].lstrip().split("  ")[0]))
    (q/(name+".hvcc")).write_bytes(data)
    if name in ("24","24000_1001"):
        if info["color_transfer"] != "smpte2084" or info["profile"] != "Main 10":
            raise AssertionError(info)
        shown=json.loads(run("ffprobe","-v","error","-show_entries","frame=best_effort_timestamp_time",
                             "-show_frames","-of","json",dst))["frames"]
        times = [round(float(f["best_effort_timestamp_time"])*1e6) for f in shown]
        (q/(name+".pts")).write_text("\n".join(map(str,times))+"\n",encoding="ascii")
        packets=json.loads(run("ffprobe","-v","error","-show_entries","packet=pts",
                               "-show_packets","-of","json",dst))["packets"]
        raw = [f["pts"] for f in packets]
        if not any(i>j for i,j in zip(raw,raw[1:])): raise AssertionError("B-frame reorder fixture changed")
        if info["r_frame_rate"] != rate: raise AssertionError(info)
    if name == "24":
        # Raw Annex B parameter sets with emulation-prevention bytes as sent through Android CSD.
        raw = run("ffmpeg","-v","error","-i",dst,"-map","0:v:0","-vframes","1","-c","copy",
                  "-bsf:v","hevc_mp4toannexb","-f","hevc","-")
        prefixes = list(re.finditer(rb"\x00\x00(?:\x00)?\x01",raw))
        csd = bytearray()
        for i, match in enumerate(prefixes):
            if ((raw[match.end()] & 0x7e) >> 1) in (32,33,34):
                end=prefixes[i+1].start() if i+1<len(prefixes) else len(raw)
                csd.extend(raw[match.start():end])
        (q/"24.annexb").write_bytes(csd)

with tempfile.TemporaryDirectory(prefix="hdr210-preview-policy.") as temp:
    q = Path(temp)
    for rate in ("24/1","24000/1001"):
        generate(q,rate.split("/")[0] if rate.startswith("24/") else "24000_1001",rate,"yuv420p10le")
    generate(q,"8bit","24/1","yuv420p")
    generate(q,"44","24/1","yuv444p10le")
    src = here.parents[1]/"src/main/java/dev/hdr210/preview"
    run("javac","-encoding","UTF-8","-d",q,here/"PreviewPolicyTest.java",src/"HevcProfile.java",
        src/"PreviewPolicy.java")
    print(run("java","-cp",q,"dev.hdr210.preview.PreviewPolicyTest",q).decode(),end="")
print("PASS real 1080p Main10 24 + 23.976 MP4, B-packet reorder, two negative profiles")
