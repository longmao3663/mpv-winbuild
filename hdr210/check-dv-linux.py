#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Fail-closed ABI preflight for caller-supplied Linux DV development binaries."""
import argparse
import json
import os
from pathlib import Path
import re
import subprocess

LOCK = json.loads(Path(__file__).with_name("dv-development.lock.json").read_text())["linux"]

def command(*args):
    return subprocess.check_output(args, text=True, stderr=subprocess.STDOUT)

def deps(binary):
    data = command("ldd", "-r", str(binary))
    if re.search(r"not found|undefined symbol", data):
        raise RuntimeError(data)
    return {m.group(1): Path(m.group(2)).resolve(strict=True)
            for m in re.finditer(r"(?m)^\s*(\S+)\s*=>\s*(/[^\n]*?)\s+\(0x[0-9a-f]+\)", data)}

def require_same(actual, expected):
    for name, path in expected.items():
        if actual.get(name) != path:
            raise RuntimeError(f"{name}: expected {path}, got {actual.get(name)}")
    placebo = [x for x in actual if x.startswith("libplacebo.so.")]
    if placebo != [LOCK["libplacebo_soname"]]:
        raise RuntimeError(f"multiple/incompatible libplacebo ABI: {placebo}")

def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--mpv", required=True, type=Path)
    p.add_argument("--libmpv", required=True, type=Path)
    p.add_argument("--ffmpeg", required=True, type=Path)
    p.add_argument("--ffmpeg-lib", required=True, type=Path)
    p.add_argument("--placebo-lib", required=True, type=Path)
    p.add_argument("--hdr210-lib", required=True, type=Path)
    a = p.parse_args()
    expected = {x: (a.ffmpeg_lib / x).resolve(strict=True) for x in LOCK["ffmpeg_sonames"]}
    expected[LOCK["libplacebo_soname"]] = (a.placebo_lib / LOCK["libplacebo_soname"]).resolve(strict=True)
    expected["libmadvr.so"] = (a.hdr210_lib / "libmadvr.so").resolve(strict=True)
    # The optional CB1 fork changes public struct layouts even if its
    # shared-library SONAME is unchanged. This lock is for stock native 420.
    if re.search(r"\bpl_cb1_processing_abi\b", command("nm", "-D", "--defined-only", str(expected[LOCK["libplacebo_soname"]]))):
        raise RuntimeError("CB1-modified ABI requires its own validated stack; do not mix it into this stock lock")
    for name, marker in (("libavutil.so.61", "av_dovi_cb1_metadata_abi"),
                         ("libavcodec.so.63", "avcodec_dovi_cb1_metadata_abi")):
        if marker in command("nm", "-D", "--defined-only", str(expected[name])):
            raise RuntimeError("CB1 FFmpeg layout requires the separate CB1 stack")
    for binary in (a.mpv, a.libmpv):
        m = deps(binary)
        require_same(m, expected)
        print(f"ABI verified: {binary.name}")
    require_same(deps(expected["libmadvr.so"]), {LOCK["libplacebo_soname"]: expected[LOCK["libplacebo_soname"]]})
    if LOCK["required_ffmpeg_bsf"] not in command(str(a.ffmpeg), "-bsfs").split():
        raise RuntimeError("required native FFmpeg dovi_split bitstream filter absent")
    print("HDR210 and native Dolby Vision share the locked libplacebo ABI; dovi_split available.")
    print("Development preflight only; not a picture-quality or TV-led acceptance test.")

if __name__ == "__main__":
    main()
