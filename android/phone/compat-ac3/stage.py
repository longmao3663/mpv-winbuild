#!/usr/bin/env python3
"""Stage one verified AC-3 extension into a new external build source set."""
import argparse
import hashlib
import re
import subprocess
from pathlib import Path

SOURCES = {
    "FfmpegAudioDecoder.java": "3e29133f941d3f94af40496d05fb18b96754e0066c23a95951baee276524e1e5",
    "FfmpegAudioRenderer.java": "340a614e99c0725a38a6c978539fe36fe28a99414da53534a9914e6242a55234",
    "FfmpegDecoderException.java": "9e73968d0802b2d7f8add911ec4dc5a6e621777e997eca74332e173c5463ad7a",
    "FfmpegLibrary.java": "d7d00601c1864f742c3e0d73f7e9b77d9946f2a9dbe5a6e8e255272bc54d2356",
    "ffmpeg_jni.cc": "2911861a0aa013b5d276805e00fd8692c41100e803741362bc7a552c11dce87a",
    "FFmpeg-LICENSE.txt": "246041b6ecf9bc32d718a62c57877c78b5eb397b6467e74ed7ae2626ab189c30",
    "Media3-LICENSE.txt": "cfc7749b96f63bd31c3c42b5c471bf756814053e847c10f3eb003417bc523d30",
}
LIBS = {"libffmpegJNI.so", "libavcodec_hdr210_ac3.so", "libswresample_hdr210_ac3.so", "libavutil_hdr210_ac3.so"}
ABI_MACHINE = {"arm64-v8a": "AArch64", "x86_64": "X86-64"}
NOTICE = "META-INF/yingchao-ac3/"
BASE = "FFmpeg 74e4393595cf2b5857f0da925c4e0dd74ea306e5\nMedia3 839c4a90f2ab36e48be73e1b5e907f3283dce72e\n"

def checked(p, checksum):
    if not p.is_file() or p.is_symlink():
        raise ValueError(f"missing regular file: {p.name}")
    data = p.read_bytes()
    if hashlib.sha256(data).hexdigest() != checksum:
        raise ValueError(f"bad hash: {p.name}")
    return data

def hashes(lines):
    entries = {}
    for line in lines.splitlines():
        val, name = line.split()
        if name not in LIBS or name in entries or not re.fullmatch("[a-f0-9]{64}", val):
            raise ValueError("unexpected native digest or name")
        entries[name] = val
    if set(entries) != LIBS:
        raise ValueError("incomplete AC-3 library set")
    return entries

def verify_native(path, tool, abi):
    text = subprocess.check_output([tool, "-hldW", path], text=True)
    align = {line.split()[-1] for line in text.splitlines() if line.strip().startswith("LOAD ")}
    names = re.findall(r"\(SONAME\).*?\[(.*?)\]", text)
    deps = set(re.findall(r"\(NEEDED\).*?\[(.*?)\]", text))
    system = {"libm.so","libc.so","libdl.so","liblog.so"}
    if (ABI_MACHINE[abi] not in text or align != {"0x4000"} or names != [path.name]
            or deps - LIBS - system or "RUNPATH" in text or "RPATH" in text):
        raise ValueError(f"wrong ELF, alignment or imports: {path.name}")

def stage(origin, llvm, abi, out):
    if not out.is_absolute() or out.resolve().is_relative_to(Path(__file__).resolve().parents[3]):
        raise ValueError("use a new absolute directory outside the checkout")
    meta, runtime = origin/"metadata", origin/"runtime"
    versions = (meta/"source-versions.txt").read_text()
    if not versions.startswith(BASE + f"ABI {abi}\nNDK Android "):
        raise ValueError("wrong source version or ABI")
    cfg = (meta/"config.h").read_text().splitlines()
    for flag in ("GPL","VERSION3","NONFREE","NETWORK","AVFORMAT","AVDEVICE","AVFILTER","VULKAN","SWSCALE"):
        if f"#define CONFIG_{flag} 0" not in cfg:
            raise ValueError(f"unsafe FFmpeg option: {flag}")
    decoders = re.findall(r"^#define CONFIG_(\w+_DECODER) 1$", (meta/"config_components.h").read_text(), re.M)
    if decoders != ["AC3_DECODER"]:
        raise ValueError("expected AC-3 only")
    sha = (meta/"runtime.sha256").read_text()
    files = {}
    for name, expected in SOURCES.items():
        data = checked(meta/name, expected)
        if name.endswith(".java"):
            files["java/androidx/media3/decoder/ffmpeg/"+name] = data
        elif name.endswith(".txt"):
            files["resources/"+NOTICE+name] = data
    files["resources/"+NOTICE+"versions.txt"] = versions.encode()
    files["resources/"+NOTICE+"runtime.sha256"] = sha.encode()
    for name, expected in hashes(sha).items():
        src = runtime/name
        verify_native(src, llvm/"llvm-readelf", abi)
        data = checked(src, expected)
        if b"/home/" in data or b"/Users/" in data:
            raise ValueError(f"host-specific build path in {name}")
        files[f"jniLibs/{abi}/{name}"] = data
    out.mkdir(mode=0o700)
    for name, data in files.items():
        dest = out/name
        dest.parent.mkdir(parents=True, exist_ok=True)
        dest.write_bytes(data)
    print(f"PASS staged {abi} AC-3 only: 4 pinned Java sources, 4 checked ELF, 2 licenses")

if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("build", type=Path)
    p.add_argument("ndk_llvm_bin", type=Path)
    p.add_argument("abi", choices=ABI_MACHINE)
    p.add_argument("new_staging_dir", type=Path)
    a = p.parse_args()
    stage(a.build, a.ndk_llvm_bin, a.abi, a.new_staging_dir)
