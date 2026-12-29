"""Verify the workspace-built Windows x64 QA SDK; not a release trust root."""
import hashlib
import json
import os
from pathlib import Path
import re
import stat
import struct
import sys

REPOSITORIES = {"mpv-winbuild", "ffmpeg", "libplacebo", "cb1", "hdr210-gpu", "mpv", "yuplayer", "libbluray"}
HEADER_NAMES = {"client.h", "render.h", "render_d3d11.h", "render_gl.h", "stream_cb.h"}
CORE = {"libmpv-2.dll", "libmadvr.dll", "libplacebo-420.dll", "avcodec-63.dll", "avformat-63.dll", "avutil-61.dll", "libbluray-4.dll"}
NOTICES = {"mpv-GPL", "mpv-LGPL", "CivetWeb", "libmadvr-LGPL", "libplacebo-LGPL", "FFmpeg-GPLv3", "CB1", "libbluray", "libudfread"}

def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()

def require(ok, message):
    if not ok:
        raise ValueError(message)

def clean_entry(path):
    require(not path.is_symlink() and path.resolve(strict=True) == path
            and not getattr(path.lstat(), "st_file_attributes", 0) & getattr(stat, "FILE_ATTRIBUTE_REPARSE_POINT", 0x400),
            f"Redirected SDK entry: {path}")

def inventory(root):
    seen = set()
    found = {}
    for path in root.rglob("*"):
        clean_entry(path)
        rel = path.relative_to(root).as_posix()
        require(all(re.fullmatch(r"[A-Za-z0-9_.+-]+", p) and not p.startswith(".") and not p.endswith(".")
                    and not re.fullmatch(r"(?i:con|prn|aux|nul|com[1-9]|lpt[1-9])", p.split(".")[0])
                    for p in rel.split("/")), f"Unsafe entry: {rel}")
        require(rel.casefold() not in seen, f"Case-fold collision: {rel}")
        seen.add(rel.casefold())
        if path.is_dir():
            continue
        require(path.is_file() and path.stat().st_size, f"Not a regular nonempty file: {rel}")
        if rel != "manifest.json":
            found[rel] = digest(path)
    return found

def pe_x64(file):
    with file.open("rb") as stream:
        require(stream.read(2) == b"MZ", f"Not PE: {file.name}")
        stream.seek(60)
        off = struct.unpack("<I", stream.read(4))[0]
        stream.seek(off)
        require(stream.read(6) == b"PE\0\0\x64\x86", f"Not x64 PE: {file.name}")

def verify_sdk(sdk, expected_manifest_sha256):
    sdk = Path(sdk).absolute()
    clean_entry(sdk)
    require(re.fullmatch(r"[a-f0-9]{64}", expected_manifest_sha256), "Explicit SDK manifest SHA256 required")
    manifest = sdk / "manifest.json"
    clean_entry(manifest)
    require(digest(manifest) == expected_manifest_sha256, "Native QA SDK manifest hash differs")
    data = json.loads(manifest.read_text(encoding="utf-8"))
    require(data.get("schema") == 1 and data.get("kind") == "yu-windows-native-sdk"
            and data.get("platform") == "windows-x64" and data.get("profile") == "qa"
            and data.get("publishable") is False and data.get("tv_led_signed_helpers") is False,
            "Not a local non-publishable native QA SDK")
    sources = data.get("sources", {})
    require(set(sources) == REPOSITORIES
            and all(re.fullmatch(r"[a-f0-9]{40}", value) for value in sources.values()), "Incomplete source identity")
    found = inventory(sdk)
    require(found == data.get("files"), "SDK file inventory mismatch")
    required = {"bin/" + p for p in CORE | {"ffprobe.exe", "mpv.exe", "mpv.com"}}
    required |= {"include/mpv/" + p for p in HEADER_NAMES}
    required |= {"lib/libmpv.dll.a", "lib/libmpv.lib", "lib/libmpv.def"}
    required |= {"licenses/" + n for n in NOTICES}
    require(required <= set(found), f"Missing required SDK files: {sorted(required - set(found))}")
    for n in found:
        allowed = (re.fullmatch(r"bin/[\w.+-]+\.dll", n)
                   or n in required or re.fullmatch(r"licenses/[\w.+-]+", n))
        require(allowed and not n.casefold().startswith("bin/d3dcompiler_47.dll"), f"Unexpected SDK file: {n}")
        if n.startswith("bin/"):
            pe_x64(sdk / n)
    require([n for n in found if n.lower().startswith("bin/libplacebo-")] == ["bin/libplacebo-420.dll"],
            "Unexpected libplacebo producer family")
    for n, h in data.get("source_products", {}).items():
        require(found.get("bin/" + n) == h, f"Producer mismatch: {n}")
    require(CORE | {"ffprobe.exe", "mpv.exe", "mpv.com"} <= data.get("source_products", {}).keys(),
            "Incomplete native producer proof")
    return data

def verify_bundle(sdk, expected_manifest_sha256, bundle):
    """Confirm the actual CMake-installed native bytes; not just ABI compatibility."""
    data = verify_sdk(sdk, expected_manifest_sha256)
    bundle = Path(bundle).absolute()
    clean_entry(bundle)
    marker = bundle / "data/windows-dv/native-qa-sdk.json"
    clean_entry(marker)
    require(digest(marker) == expected_manifest_sha256, "Native QA bundle manifest mismatch")
    runtime = {Path(n).name: h for n,h in data["files"].items() if n.startswith("bin/") and n.endswith(".dll")}
    runtime["data/windows-dv/ffprobe.exe"] = data["files"]["bin/ffprobe.exe"]
    runtime.update({n:h for n,h in data["files"].items() if n.startswith("licenses/")})
    for name, expected in runtime.items():
        file = bundle / name
        clean_entry(file)
        require(digest(file) == expected, f"App differs from native SDK: {name}")
    pin = bundle / "data/windows-dv/ffprobe.sha256"
    clean_entry(pin)
    require(pin.read_text(encoding="ascii").strip() == runtime["data/windows-dv/ffprobe.exe"],
            "Installed probe pin mismatch")
    pe_x64(bundle / "YUPlayer.exe")
    require(not any(re.search(r"(?i)(updater|InstallHelper|ProtectedHelper|RecoveryHost|yu-tvled-p1-trial).*\.exe$",
                              p.name) for p in bundle.rglob("*.exe")), "Forbidden helper in QA runner")
    return data

if __name__ == "__main__":
    if len(sys.argv) not in (3, 5) or (len(sys.argv) == 5 and sys.argv[3] != "--bundle"):
        raise SystemExit("usage: verify_native_qa_sdk.py <sdk> <expected manifest sha256> [--bundle <runner dir>]")
    if len(sys.argv) == 5:
        verify_bundle(sys.argv[1], sys.argv[2], sys.argv[4])
    else:
        verify_sdk(sys.argv[1], sys.argv[2])
    print("Same-job native QA SDK inventory verified (not a release verification)")
