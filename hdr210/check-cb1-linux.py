#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Check the complete x86_64 native/CB1 development ABI; not a playback test."""
import argparse
import hashlib
import ctypes as C
import importlib.util
import sys
sys.dont_write_bytecode = True
import json
from pathlib import Path
import platform
import subprocess

HERE=Path(__file__).resolve().parent
LOCK=json.loads((HERE/"cb1-development.lock.json").read_text())["runtime"]
spec=importlib.util.spec_from_file_location("native_check",HERE/"check-dv-linux.py")
native=importlib.util.module_from_spec(spec)
spec.loader.exec_module(native)

def fp(dso, name, result_type, want):
    fn=getattr(dso,name)
    fn.argtypes=[]
    fn.restype=result_type
    got=fn()
    if got != int(want,16):
        raise RuntimeError(f"{name}: expected {want}, got {got:#x}")
    print(f"{name}: {got:#x}")

def installed_copies(binary, actual, expected, allowed):
    """Meson installs two local runtime copies next to mpv/libmpv. Accept
    only those literal provider locations, and only byte-identical libraries.
    Do not broaden the FFmpeg loader identity or the old check by default.
    """
    if not allowed:
        return expected
    checked = dict(expected)
    prefix = Path(binary).resolve(strict=True).parent.parent
    for name in (LOCK["libplacebo_soname"], "libmadvr.so"):
        provider = actual.get(name)
        candidate = prefix / "lib" / name
        if provider == expected[name] or provider is None:
            continue
        if (candidate.is_file() and not candidate.is_symlink()
                and provider == candidate.resolve(strict=True)
                and hashlib.sha256(candidate.read_bytes()).digest() ==
                    hashlib.sha256(expected[name].read_bytes()).digest()):
            checked[name] = provider
    return checked


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--ffmpeg-lib",type=Path,required=True)
    p.add_argument("--placebo-lib",type=Path,required=True)
    p.add_argument("--hdr210-lib",type=Path,required=True)
    p.add_argument("--ffmpeg",type=Path,required=True)
    p.add_argument("--mpv",type=Path)
    p.add_argument("--libmpv",type=Path)
    p.add_argument("--deps-only",action="store_true")
    p.add_argument("--allow-installed-copy",action="store_true",help="accept byte-identical Meson-installed local LP/HDR210 copies")
    a=p.parse_args()
    if platform.system()!="Linux" or platform.machine()!="x86_64":
        p.error("this ABI lock is for Linux x86_64")
    if not a.deps_only and not (a.mpv and a.libmpv):
        p.error("full preflight requires --mpv and --libmpv")
    expected={x:(a.ffmpeg_lib/x).resolve(strict=True) for x in LOCK["ffmpeg_sonames"]}
    pl=LOCK["libplacebo_soname"]
    expected[pl]=(a.placebo_lib/pl).resolve(strict=True)
    expected["libmadvr.so"]=(a.hdr210_lib/"libmadvr.so").resolve(strict=True)
    # Verify real loaded ELF dependency paths BEFORE querying C ABI markers.
    native.require_same(native.deps(expected["libmadvr.so"]),{pl:expected[pl]})
    ffdeps=native.deps(a.ffmpeg)
    for k in LOCK["ffmpeg_sonames"]:
        if ffdeps.get(k)!=expected[k]:
            raise RuntimeError(f"ffmpeg CLI: {k}: {ffdeps.get(k)} != {expected[k]}")
    if not a.deps_only:
        for binary in (a.mpv,a.libmpv):
            actual=native.deps(binary)
            native.require_same(actual,installed_copies(binary,actual,expected,a.allow_installed_copy))
            print(f"exact runtime libraries: {binary}")
    lp=C.CDLL(str(expected[pl]))
    for name,want in LOCK["libplacebo_cb1_abis"].items():
        fp(lp,name,C.c_uint,want)
    for name,soname in (("av_dovi_cb1_metadata_abi","libavutil.so.61"),
                        ("avcodec_dovi_cb1_metadata_abi","libavcodec.so.63")):
        fp(C.CDLL(str(expected[soname])),name,C.c_uint64,LOCK["ffmpeg_metadata_abi"])
    fp(C.CDLL(str(expected["libmadvr.so"])),"hdr210_gpu_cb1_libplacebo_abi",
       C.c_uint64,LOCK["hdr210_cb1_libplacebo_abi"])
    if "dovi_split" not in native.command(str(a.ffmpeg),"-bsfs").split():
        raise RuntimeError("missing dovi_split")
    if not a.deps_only:
        opts=native.command(str(a.mpv),"--no-config","--list-options")
        line=next((s for s in opts.splitlines() if s.split() and s.split()[0]=="--cb1-reference"),"")
        if not line or "default:" not in line.lower() or "off" not in line.lower().split("default:")[-1]:
            raise RuntimeError(f"CB1 option missing or not default off: {line}")
    print("PASS: exact matched modified Dolby Vision ABI; no picture or physical-display claim")

if __name__=="__main__":
    main()
