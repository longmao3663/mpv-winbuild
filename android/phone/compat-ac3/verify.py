#!/usr/bin/env python3
"""Verify an optional AC-3 extension against the isolated, local pinned build stage."""
import argparse
import hashlib
from pathlib import Path
import re
import runpy
import subprocess
import zipfile

STAGE = runpy.run_path(str(Path(__file__).with_name("stage.py")))

def verify(z, stage, abi):
    """Return exact native names for the caller's whole-archive roster check."""
    notices = STAGE["NOTICE"]
    meta = stage/"resources"/notices
    files = {notices + x for x in ("runtime.sha256", "versions.txt", "Media3-LICENSE.txt", "FFmpeg-LICENSE.txt")}
    if {n for n in z.namelist() if n.startswith(notices)} != files:
        raise ValueError("AC-3 license or digest records missing")
    for n in files:
        if z.read(n) != (stage/"resources"/n).read_bytes():
            raise ValueError(f"AC-3 bundled notice mismatch: {n}")
    if not z.read(notices+"versions.txt").decode().startswith(STAGE["BASE"]+f"ABI {abi}\nNDK Android "):
        raise ValueError("AC-3 version or ABI mismatch")
    for name, expected in STAGE["SOURCES"].items():
        if name.endswith(".txt"):
            STAGE["checked"](meta/name, expected)
        if name.endswith(".java"):
            STAGE["checked"](stage/"java/androidx/media3/decoder/ffmpeg"/name, expected)
    dex = b"".join(z.read(n) for n in z.namelist() if re.fullmatch(r"classes\d*\.dex", n))
    for name in ("FfmpegAudioRenderer", "FfmpegAudioDecoder", "FfmpegLibrary", "FfmpegDecoderException"):
        if f"Landroidx/media3/decoder/ffmpeg/{name};".encode() not in dex:
            raise ValueError(f"AC-3 missing {name}")
    libs = set()
    for name, digest in STAGE["hashes"]((meta/"runtime.sha256").read_text()).items():
        item = f"lib/{abi}/{name}"
        if (z.getinfo(item).compress_type != zipfile.ZIP_STORED
                or STAGE["checked"](stage/"jniLibs"/abi/name, digest) != z.read(item)):
            raise ValueError(f"AC-3 library mismatch: {item}")
        libs.add(item)
    print(f"PASS AC-3 extension exact {abi} libs, DEX renderer and decoder, license and version records")
    return libs

if __name__ == "__main__":
    p = argparse.ArgumentParser(description="Check the uninstalled, x86_64-only emulator artifact (no private SDK)")
    p.add_argument("unsigned_apk", type=Path)
    p.add_argument("staged_ac3", type=Path)
    p.add_argument("build_tools_35", type=Path)
    args = p.parse_args()
    bt, apk = args.build_tools_35, args.unsigned_apk
    with zipfile.ZipFile(apk) as z:
        if z.testzip() is not None or len(z.namelist()) != len(set(z.namelist())):
            raise ValueError("invalid unsigned archive")
        expected = verify(z, args.staged_ac3, "x86_64")
        if ({n for n in z.namelist() if n.startswith("lib/")} != expected or
                {n for n in z.namelist() if n.startswith("assets/")} != {"assets/av-test.mp4", "assets/pq-test.mp4"}):
            raise ValueError("unexpected extras in test package")
    subprocess.run([bt/"zipalign", "-c", "-P", "16", "4", apk], check=True)
    badging = subprocess.check_output([bt/"aapt2", "dump", "badging", apk], text=True)
    if (not badging.startswith("package: name='dev.hdr210.phone.preview.dual.g11m2ts' versionCode='106' versionName='1.4.1-g11-m2ts'")
            or "uses-permission" in badging or "application-debuggable" in badging
            or "launchable-activity: name='dev.hdr210.phone.CinemaActivity'" not in badging):
        raise ValueError("wrong emulator identity/permissions")
    sig = subprocess.run([bt/"apksigner","verify",apk], stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    if not sig.returncode or b"Missing META-INF/MANIFEST.MF" not in sig.stdout or b"APK Sig Block 42" in apk.read_bytes():
        raise ValueError("expected unsigned emulator candidate")
    print("PASS x86_64 only, aligned, no private assets, no permissions, unsigned:", hashlib.sha256(apk.read_bytes()).hexdigest())
