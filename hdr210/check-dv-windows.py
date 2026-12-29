#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Verify an already-built Windows modified-ABI DV SDK; never builds or downloads."""
import argparse
import ctypes as C
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys

LOCK = json.loads(Path(__file__).with_name("windows-dv-development.lock.json").read_text(encoding="utf-8"))

def require(condition, message):
    if not condition:
        raise RuntimeError(message)

def read(path):
    return json.loads(path.read_text(encoding="utf-8"))

def sha(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()

def pe_x64(path):
    with path.open("rb") as stream:
        if stream.read(2) != b"MZ":
            return False
        stream.seek(60)
        offset = int.from_bytes(stream.read(4), "little")
        stream.seek(offset)
        return stream.read(6) == b"PE\0\0\x64\x86"

def inventory(root, manifest):
    paths = {p.relative_to(root).as_posix(): p for p in root.rglob("*") if p.is_file() and p != root / "manifest.json"}
    require(paths.keys() == manifest["files"].keys(), "SDK inventory differs from manifest")
    for name, path in paths.items():
        require(path.resolve().is_relative_to(root), "SDK symlink escapes root")
        require(sha(path) == manifest["files"][name], f"Hash mismatch: {name}")

def verify(root, engine_lock, profile):
    manifest = read(root / "manifest.json")
    inv = manifest["files"]
    profile_lock = LOCK["profiles"][profile]
    external = read(engine_lock)
    require(manifest["schema"] == 1 and manifest["platform"] == "windows-x64" and manifest["consumer"] == "flynarwhal", "Not a Windows libmpv SDK")
    require(manifest["client_api"] == LOCK["runtime"]["client_api"], "Incorrect libmpv client ABI")
    require(manifest["engine_lock_sha256"] == sha(engine_lock), "Caller engine lock does not match the SDK")
    require(manifest["engine"] == external["repositories"], "Engine sources not matched")
    require(manifest["engine"]["mpv-src"] == profile_lock["mpv"], "Wrong pinned mpv revision")
    require(manifest["features"] == external["windows"]["features"] == profile_lock["features"], "Feature profile mismatch")
    require(manifest["abi_profile"] == external["windows"]["abi_profile"], "ABI profile mismatch")
    deps = manifest["runtime_dependencies"]
    require(deps == external["windows"]["runtime_dependencies"], "Runtime dependency pin mismatch")
    require(deps["ffmpeg"] == {"version": LOCK["runtime"]["ffmpeg_release"], "git_commit": LOCK["source"]["ffmpeg"]}, "FFmpeg source mismatch")
    require(deps["libplacebo"] == {"version": LOCK["runtime"]["libplacebo_version"], "git_commit": LOCK["source"]["libplacebo"], "dll": LOCK["runtime"]["libplacebo_dll"]}, "libplacebo source mismatch")
    require(manifest["patch_sha256"] == external["windows"]["fly_label_patch_sha256"], "App label compatibility patch mismatch")
    if "cb1_source_commit" in profile_lock:
        require(manifest["cb1_source_commit"] == external["windows"]["cb1_source_commit"] == profile_lock["cb1_source_commit"], "Wrong CB1 source")
    mandatory = ["bin/libmpv-2.dll", "bin/ffprobe.exe", "bin/avformat-63.dll", "bin/avfilter-12.dll", "lib/libmpv.lib", "lib/libmpv.dll.a", "include/mpv/client.h"]
    mandatory += ["bin/" + name for name in LOCK["runtime"]["markers"]]
    require(all(name in inv for name in mandatory), "Incomplete libmpv/FFmpeg/HDR210 SDK")
    inventory(root, manifest)
    bin_dir = root / "bin"
    require([p.name for p in bin_dir.glob("libplacebo-*.dll")] == [LOCK["runtime"]["libplacebo_dll"]], "Missing, multiple, or incompatible libplacebo ABI")
    for p in bin_dir.iterdir():
        if p.suffix.lower() in (".dll", ".exe"):
            require(pe_x64(p), f"Wrong PE architecture: {p.name}")
    actual = verify_runtime(bin_dir, profile_lock["features"]["cb1_reference"], LOCK["source"]["ffmpeg"])
    return {"profile": profile, "files": len(inv), **actual}

def verify_runtime(bin_dir, cb1_reference, ffmpeg_source, *, native_qa=False):
    C.windll.kernel32.SetErrorMode(0x0001 | 0x0002 | 0x8000)
    get_path = C.windll.kernel32.GetModuleFileNameW
    get_path.argtypes = [C.c_void_p, C.c_wchar_p, C.c_uint]
    get_path.restype = C.c_uint

    def load(name):
        lib = C.CDLL(str(bin_dir / name), winmode=0x1100) if native_qa else C.CDLL(str(bin_dir / name))
        buf = C.create_unicode_buffer(32768)
        require(get_path(lib._handle, buf, len(buf)) > 0 and Path(buf.value).resolve() == (bin_dir / name).resolve(), f"Wrong actual DLL provider: {name}")
        return lib

    with os.add_dll_directory(str(bin_dir)):
        mpv = load("libmpv-2.dll")
        mpv.mpv_client_api_version.restype = C.c_ulong
        require(mpv.mpv_client_api_version() == 0x20007, "Actual client API is not 2.7")
        for dll, markers in LOCK["runtime"]["markers"].items():
            provider = load(dll)
            for name, expected in markers.items():
                query = getattr(provider, name)
                query.restype = C.c_uint64 if not native_qa or dll in {"avutil-61.dll", "avcodec-63.dll", "libmadvr.dll"} else C.c_uint
                require(query() == int(expected, 16), f"Bad runtime marker {dll}:{name}")

        mpv.mpv_create.restype = C.c_void_p
        mpv.mpv_initialize.argtypes = [C.c_void_p]
        mpv.mpv_terminate_destroy.argtypes = [C.c_void_p]
        mpv.mpv_set_option_string.argtypes = [C.c_void_p, C.c_char_p, C.c_char_p]
        ctx = mpv.mpv_create()
        require(ctx, "mpv rejects the runtime ABI")
        try:
            require(mpv.mpv_set_option_string(ctx, b"config", b"no") >= 0, "Unable to isolate configuration")
            require(mpv.mpv_set_option_string(ctx, b"hdr210-show-labels", b"no") >= 0, "Missing app label option")
            if native_qa:
                for option in (b"vo", b"ao"):
                    require(mpv.mpv_set_option_string(ctx, option, b"null") >= 0,
                            "Unable to isolate QA playback output")
            if cb1_reference:
                require(mpv.mpv_set_option_string(ctx, b"cb1-reference", b"sdr") >= 0, "Missing CB1 route")
                require(mpv.mpv_set_option_string(ctx, b"cb1-reference", b"off") >= 0, "Cannot restore CB1 default-off")
            require(mpv.mpv_initialize(ctx) >= 0, "Actual libmpv initialization failed")
        finally:
            mpv.mpv_terminate_destroy(ctx)
    env = dict(os.environ)
    env["PATH"] = os.pathsep.join([str(bin_dir), str(Path(os.environ["SystemRoot"]) / "System32")])
    probe = str(bin_dir / "ffprobe.exe")
    v = subprocess.check_output([probe, "-version"], text=True, errors="replace", cwd=bin_dir, env=env)
    require(ffmpeg_source[:7] in v.splitlines()[0], "Unexpected ffprobe build")
    bsfs = subprocess.check_output([probe, "-bsfs"], text=True, errors="replace", cwd=bin_dir, env=env)
    require("dovi_split" in bsfs.split(), "Required dovi_split bitstream filter absent")
    return {"client_api": "2.7", "runtime_markers": "actual match", "ffprobe": v.splitlines()[0], "dovi_split": True}

def verify_native_qa(root, manifest_sha):
    # Only current-job QA schema, never the old SDK/profile schema. The
    # existing historical profile's revision/feature pins remain independent.
    sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
    from windows_sdk_contract import verify_sdk
    manifest = verify_sdk(root, manifest_sha)
    actual = verify_runtime(root / "bin", True, manifest["sources"]["ffmpeg"], native_qa=True)
    return {"profile": "native-qa", "publishable": False, "files": len(manifest["files"]), **actual}

def parse(argv=None):
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--sdk", type=Path, required=True)
    p.add_argument("--engine-lock", type=Path)
    p.add_argument("--profile", choices=LOCK["profiles"])
    p.add_argument("--native-qa", action="store_true")
    p.add_argument("--manifest-sha256")
    a = p.parse_args(argv)
    if a.native_qa:
        if a.engine_lock or a.profile or not a.manifest_sha256:
            p.error("Native QA requires its explicit manifest SHA and excludes historical engine lock/profile")
        if len(a.manifest_sha256) != 64 or any(c not in "0123456789abcdef" for c in a.manifest_sha256):
            p.error("Invalid native QA manifest SHA")
    else:
        if not a.engine_lock or a.manifest_sha256:
            p.error("Historical profile requires --engine-lock and excludes native QA manifest SHA")
        a.profile=a.profile or "native"
    return a

def main():
    a = parse()
    require(os.name == "nt", "Windows only")
    if a.native_qa:
        result = verify_native_qa(a.sdk.absolute(), a.manifest_sha256)
    else:
        result = verify(a.sdk.resolve(strict=True), a.engine_lock.resolve(strict=True), a.profile)
    print(json.dumps(result, indent=2))
    print("Development preflight PASS; not physical HDR, TV-led, performance or redistribution approval.")

if __name__ == "__main__":
    main()
