"""Source-built Windows Blu-ray producer (development QA, no BD-J/JAR build)."""
from pathlib import Path
import hashlib
import json
import re
import subprocess as sp

def sha(p):
    h = hashlib.sha256()
    with Path(p).open("rb") as stream:
        for block in iter(lambda: stream.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()

def git(repo, *args):
    # Limit ownership exception to this exact locally selected checkout.
    return sp.check_output(
        ["git", "-c", "safe.directory=" + repo.as_posix(), "-C", str(repo), *args],
        text=True, encoding="utf-8").strip()

def dependency_source(source):
    nested = source / "contrib/libudfread"
    tree = git(source, "ls-tree", "HEAD", "contrib/libudfread")
    m = re.fullmatch(r"160000 commit ([a-f0-9]{40})\tcontrib/libudfread", tree)
    if not m or not nested.is_dir() or nested.resolve() != nested:
        raise ValueError("libudfread Git submodule absent or invalid")
    if git(nested, "rev-parse", "HEAD") != m[1]:
        raise ValueError("libudfread revision does not match the parent gitlink")
    for checkout in (source, nested):
        if git(checkout, "status", "--porcelain", "--untracked-files=normal"):
            raise ValueError("libbluray or nested libudfread contains changes")
        index = git(checkout, "ls-files", "-v")
        if any(line.startswith("S ") or (line and line[0].islower()) for line in index.splitlines()):
            raise ValueError("libbluray or nested libudfread has hidden index state")
    return {"libbluray": git(source, "rev-parse", "HEAD"), "libudfread": m[1]}

def build_bluray(source, build, prefix, native, meson, ninja, env, log, jobs, run):
    source = source.resolve(strict=True)
    sources = dependency_source(source)
    # Force the committed libudfread gitlink even when a system provider exists.
    run([meson, "setup", build, source, "--native-file", native,
         "--wrap-mode=nodownload", "--force-fallback-for=libudfread",
         "--buildtype=release", "-Dbackend_max_links=1", f"--prefix={prefix}", "--libdir=lib",
         "--bindir=bin", "-Ddefault_library=shared", "-Dembed_udfread=true",
         "-Dlibudfread:embed_udfread=true", "-Dbdj_jar=disabled",
         "-Dfreetype=enabled", "-Dlibxml2=enabled",
         "-Denable_tools=true", "-Denable_examples=false",
         "-Denable_devtools=false"], env, log)
    run([ninja, "-C", build, "-j", jobs, "install"], env, log)
    targets = json.loads((build/"meson-info/intro-targets.json").read_text(encoding="utf-8"))
    # Confirm the nested subproject was actually compiled, not merely checked out.
    udf = [t for t in targets if t.get("subproject") == "libudfread" and t["type"] == "static library" and t["name"] == "udfread"]
    if len(udf) != 1 or not all(Path(f).is_file() for f in udf[0]["filename"]):
        raise ValueError("libudfread embedded source producer missing")
    required = ("bin/libbluray-4.dll", "lib/libbluray.dll.a",
                "lib/pkgconfig/libbluray.pc", "include/libbluray/bluray.h",
                "include/libbluray/bluray-version.h")
    artifacts = {}
    for name in required:
        p = prefix/name
        if not p.is_file() or not p.stat().st_size:
            raise ValueError(f"libbluray install missing {name}")
        artifacts[name] = sha(p)
    meta = (prefix/"lib/pkgconfig/libbluray.pc").read_text(encoding="utf-8")
    if not re.search(r"^Version:\s*1\.5\.2\s*$", meta, re.M):
        raise ValueError("unexpected installed libbluray API version (update the version contract if intentional)")
    if dependency_source(source) != sources:
        raise ValueError("libbluray source identity changed during build")
    return {"sources": sources, "version": "1.5.2",
            "soname": "libbluray-4.dll", "libudfread_embedded": True,
            "bdj_jar_built": False, "artifacts": artifacts,
            "udfread_static": {Path(f).name: sha(f) for f in udf[0]["filename"]}}

def verify_runtime(stage):
    """Confirm the staged DLL API version and FFmpeg's resolved Blu-ray module."""
    import ctypes
    import os
    stage = Path(stage).resolve(strict=True)
    dll = stage / "libbluray-4.dll"
    avformats = list(stage.glob("avformat-*.dll"))
    if len(avformats) != 1 or not dll.is_file():
        raise ValueError("staged Blu-ray or FFmpeg provider is missing/ambiguous")
    kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel32.GetModuleHandleW.restype = ctypes.c_void_p
    kernel32.GetModuleHandleW.argtypes = [ctypes.c_wchar_p]
    kernel32.GetModuleFileNameW.restype = ctypes.c_uint32
    kernel32.GetModuleFileNameW.argtypes = [ctypes.c_void_p, ctypes.c_wchar_p, ctypes.c_uint32]
    with os.add_dll_directory(str(stage)):
        # FFmpeg must itself import the DLL; do not prime the loader by opening
        # libbluray first (that would mask a wrong/import-free build).
        av = ctypes.CDLL(str(avformats[0]), winmode=0x1100)
        handle = kernel32.GetModuleHandleW(dll.name)
        if not handle:
            raise ValueError("FFmpeg did not resolve the Blu-ray provider")
        buffer = ctypes.create_unicode_buffer(32768)
        length = kernel32.GetModuleFileNameW(handle, buffer, len(buffer))
        if not length or length >= len(buffer) or Path(buffer.value).resolve() != dll:
            raise ValueError("FFmpeg resolved a different Blu-ray provider")
        lib = ctypes.CDLL(None, handle=handle)
        ver = [ctypes.c_int() for _ in range(3)]
        lib.bd_get_version.argtypes = [ctypes.POINTER(ctypes.c_int)] * 3
        lib.bd_get_version.restype = None
        lib.bd_get_version(*(ctypes.byref(v) for v in ver))
        if tuple(v.value for v in ver) != (1, 5, 2):
            raise ValueError("staged runtime is not libbluray 1.5.2")
        if not lib.bd_open or not lib.bd_get_titles or not lib.bd_read or not lib.bd_close:
            raise ValueError("required Blu-ray exports missing")
        print(json.dumps({"bluray_runtime": "1.5.2",
                          "loaded_by_ffmpeg": True, "sha256": sha(dll)}))

if __name__ == "__main__":
    import argparse
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--verify-stage", type=Path, required=True)
    verify_runtime(parser.parse_args().verify_stage)
