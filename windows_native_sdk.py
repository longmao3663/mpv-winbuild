"""Construct a native QA SDK without historical archives or DLL replacement."""
from pathlib import Path
import json
import os
import re
import shutil
import subprocess
from windows_sdk_contract import CORE, HEADER_NAMES, digest, inventory, pe_x64, verify_sdk

def copy_product(src_path, target):
    src_path = Path(src_path).resolve(strict=True)
    if not src_path.is_file() or target.exists():
        raise ValueError(f"Missing input or duplicate target: {target.name}")
    shutil.copy2(src_path, target)

def ms_lib():
    tool = shutil.which("lib.exe")
    if tool:
        return Path(tool).resolve(strict=True)
    vswhere = Path(os.environ.get("ProgramFiles(x86)", r"C:\Program Files (x86)")) / "Microsoft Visual Studio/Installer/vswhere.exe"
    base = subprocess.check_output([vswhere, "-latest", "-products", "*", "-requires",
                                    "Microsoft.VisualStudio.Component.VC.Tools.x86.x64",
                                    "-property", "installationPath"], text=True).strip()
    matches = sorted((Path(base)/"VC/Tools/MSVC").glob("*/bin/Hostx64/x64/lib.exe"), reverse=True)
    if not matches:
        raise RuntimeError("MSVC x64 lib.exe missing")
    return matches[0]

def create_sdk(*, job, src, gcc, bins, heads, stage, ffprobe, products):
    """Requires the actual same-job producers; emits a directory, never a release archive."""
    job = Path(job).resolve(strict=True)
    src = ({k:Path(v).resolve(strict=True) for k,v in src.items()}
           if isinstance(src, dict) else {k:Path(src).resolve(strict=True)/k for k in heads})
    def source(rel):
        repo, tail = rel.split("/", 1)
        return src[repo]/tail
    stage = Path(stage).resolve(strict=True)
    sdk = job / "sdk"
    if sdk.exists() or not stage.is_relative_to(job):
        raise ValueError("SDK output must be an unused directory in this native job")
    all_products = dict(products)
    all_products["ffprobe.exe"] = Path(ffprobe)
    required = CORE | {"mpv.exe", "mpv.com", "ffprobe.exe"}
    if not required <= all_products.keys():
        raise ValueError(f"Missing native producer proof: {sorted(required - all_products.keys())}")
    for name, product in all_products.items():
        path = Path(product).resolve(strict=True)
        if not path.is_relative_to(job) or path.is_relative_to(stage) or path.name != name:
            raise ValueError(f"Not a direct native-job product: {name}")
        if name != "ffprobe.exe" and digest(path) != digest(stage / name):
            raise ValueError(f"Incorrect stage provider: {name}")
    for directory in ("bin", "lib", "include/mpv", "licenses"):
        (sdk/directory).mkdir(parents=True, exist_ok=True)
    bindir = sdk / "bin"
    objdump = Path(gcc).with_name("objdump.exe")
    for p in stage.iterdir():
        if p.name in {"mpv.exe", "mpv.com"} or p.suffix.lower() == ".dll":
            if p.name.casefold() != "d3dcompiler_47.dll":
                copy_product(p, bindir/p.name)
    copy_product(ffprobe, bindir/"ffprobe.exe")
    # ffprobe may require more DLLs than mpv; scan every seed recursively.
    # Do not copy OS DLLs or reuse an alternate DLL for an existing filename.
    pending = list(bindir.iterdir())
    found = {p.name.casefold(): p for p in pending}
    system = Path(os.environ["SystemRoot"]) / "System32"
    while pending:
        exe = pending.pop()
        pe_x64(exe)
        trace = subprocess.check_output([objdump, "-p", exe], text=True, errors="replace")
        for dll in re.findall(r"^\s*DLL Name: (.+)$", trace, re.M|re.I):
            dll = dll.strip()
            if not re.fullmatch(r"[\w.+-]+\.dll", dll, flags=re.I):
                raise ValueError(f"Invalid import: {dll}")
            key = dll.casefold()
            if key in found or key.startswith(("api-ms-win-", "ext-ms-win-")):
                continue
            if key == "d3dcompiler_47.dll":
                if not (system/dll).exists():
                    raise ValueError("System D3DCompiler is missing")
                continue
            candidate = next((Path(b)/dll for b in bins if (Path(b)/dll).is_file()), None)
            if candidate:
                copy_product(candidate, bindir/dll)
                pending.append(bindir/dll)
                found[key] = bindir/dll
            elif not (system/dll).exists():
                raise ValueError(f"Missing dependency {dll} for {exe.name}")
    for name in required:
        if digest(bindir/name) != digest(Path(all_products[name])):
            raise ValueError(f"Wrong SDK producer: {name}")
    sdk_lib = sdk/"lib"
    copy_product(job/"mpv/libmpv.dll.a", sdk_lib/"libmpv.dll.a")
    trace = subprocess.check_output([objdump, "-p", bindir/"libmpv-2.dll"], text=True, errors="replace")
    match = re.search(r"\[Ordinal/Name Pointer\] Table[^\n]*\n(.*?)(?:\n\s*\n|\Z)", trace, re.S)
    if not match:
        raise RuntimeError("Cannot locate libmpv export table")
    symbols = re.findall(r"^\s*\[\s*\d+\]\s+(?:\+base\[\s*\d+\]\s+[0-9a-fA-F]+\s+)?(mpv_[A-Za-z0-9_]+)\s*$", match[1], re.M)
    if "mpv_create" not in symbols or "mpv_client_api_version" not in symbols:
        raise RuntimeError("Incomplete mpv export table")
    def_file = sdk_lib/"libmpv.def"
    def_file.write_text("LIBRARY libmpv-2.dll\nEXPORTS\n" + "\n".join(sorted(set(symbols)))+"\n", encoding="ascii")
    lib_tool = ms_lib()
    # lib.exe also writes a sibling .exp; do not put intermediates in the SDK.
    intermediates = job/"msvc-import"
    intermediates.mkdir()
    subprocess.run([lib_tool, "/nologo", "/machine:x64", f"/def:{def_file}", f"/out:{intermediates/'libmpv.lib'}"], cwd=intermediates, check=True)
    copy_product(intermediates/"libmpv.lib", sdk_lib/"libmpv.lib")
    for name in HEADER_NAMES:
        copy_product(source("mpv/include/mpv/"+name), sdk/"include/mpv"/name)
    notices = {
        "mpv-GPL":"mpv/LICENSE.GPL", "mpv-LGPL":"mpv/LICENSE.LGPL",
        "CivetWeb":"mpv/subprojects/cinema-civetweb/LICENSE.md", "libmadvr-LGPL":"hdr210-gpu/LICENSE.LGPL",
        "libplacebo-LGPL":"libplacebo/LICENSE", "FFmpeg-GPLv3":"ffmpeg/COPYING.GPLv3",
        "FFmpeg-LGPLv2.1":"ffmpeg/COPYING.LGPLv2.1", "FFmpeg-LGPLv3":"ffmpeg/COPYING.LGPLv3",
        "CB1":"cb1/LICENSE", "libbluray":"libbluray/COPYING", "libudfread":"libbluray/contrib/libudfread/COPYING",
    }
    for dest, rel in notices.items():
        copy_product(source(rel), sdk/"licenses"/dest)
    # Preserve the available external-package notices from the provisioned
    # toolchain. This does not assert complete redistributable license closure.
    for b in map(Path, bins):
        licenses = b.parent/"share/licenses"
        if licenses.is_dir():
            for notice in sorted(licenses.glob("*/*")):
                if notice.is_file() and notice.stat().st_size:
                    name = "deps-"+re.sub(r"[^A-Za-z0-9_.+-]", "_", notice.parent.name+"-"+notice.name)
                    target = sdk/"licenses"/name
                    if not target.exists():
                        copy_product(notice, target)
                    elif digest(notice)!=digest(target):
                        raise ValueError(f"Conflicting external notice: {name}")
    clean = os.environ.copy()
    clean["PATH"] = str(system) + os.pathsep + os.environ["SystemRoot"]
    subprocess.run([bindir/"ffprobe.exe", "-version"], cwd=bindir, env=clean, check=True)
    metadata = {"schema":1, "kind":"yu-windows-native-sdk", "platform":"windows-x64", "profile":"qa",
                "publishable":False, "tv_led_signed_helpers":False, "sources":heads,
                "source_products":{n:digest(Path(f)) for n,f in all_products.items()},
                "files":inventory(sdk),
                "tool_sha256":{"objdump":digest(objdump), "msvc_lib":digest(lib_tool)}}
    manifest = sdk/"manifest.json"
    manifest.write_text(json.dumps(metadata, sort_keys=True, indent=2)+"\n", encoding="utf-8")
    manifest_sha = digest(manifest)
    verify_sdk(sdk, manifest_sha)
    return {"sdk_path":str(sdk), "manifest_sha256":manifest_sha, "artifacts":metadata["files"],
            "source_products":metadata["source_products"], "tv_led_signed_helpers":False}
