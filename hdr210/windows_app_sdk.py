"""Build and stage the native x64 app SDK beside the Windows portable player."""
import json
import os
from pathlib import Path
import re
import shutil
import subprocess

from dual_artifacts import (LOCKFILE, clean_probe_env, output, probe_command,
                            publish_manifest, require, sha)
from package_mpv_hdr210 import import_libraries
from prepare import git


def tool(tool_name, msvc=False):
    found = shutil.which(tool_name)
    if found:
        return Path(found)
    if msvc:
        vswhere = Path(os.environ["ProgramFiles(x86)"]) / "Microsoft Visual Studio/Installer/vswhere.exe"
        if vswhere.is_file():
            installation = output(vswhere, "-latest", "-products", "*", "-requires",
                                  "Microsoft.VisualStudio.Component.VC.Tools.x86.x64",
                                  "-property", "installationPath")
            if installation:
                root = Path(installation) / "VC/Tools/MSVC"
                for candidate in sorted(root.glob(f"*/bin/Hostx64/x64/{tool_name}"), reverse=True):
                    return candidate
    else:
        for root in ("ProgramFiles", "ProgramFiles(x86)"):
            candidate = Path(os.environ.get(root, "C:/Program Files")) / "7-Zip" / tool_name
            if candidate.is_file():
                return candidate
    raise FileNotFoundError(f"Missing {tool_name} (install x64 MSVC build tools and 7-Zip for -WithSdk)")


def pe_x64(path):
    contents = path.read_bytes()
    if contents[:2] != b"MZ" or len(contents) < 64:
        return False
    start = int.from_bytes(contents[60:64], "little")
    return contents[start:start + 6] == b"PE\0\0\x64\x86"


def windows_closure(directory, dependencies):
    tools = Path(shutil.which("objdump")).resolve().parent
    system = Path(os.environ["SystemRoot"]) / "System32"
    pending = list(directory.glob("*.dll"))
    seen = {p.name.lower() for p in pending}
    require("libmadvr.dll" in {x.lower() for x in import_libraries(directory / "libmpv-2.dll")},
            "libmpv is not linked to libmadvr")
    while pending:
        binary = pending.pop()
        require(pe_x64(binary), f"Not a Windows x64 PE DLL: {binary.name}")
        for name in sorted(import_libraries(binary)):
            key = name.lower()
            require(Path(name).name == name and re.fullmatch(r"[\w.+-]+\.dll", name, flags=re.I),
                    f"Unsupported DLL import name {name}")
            if key in seen or key.startswith(("api-ms-", "ext-ms-")):
                continue
            seen.add(key)
            if key == "d3dcompiler_47.dll":
                require((system / name).is_file(), f"Missing system shader compiler: {name}")
                continue
            for base in (dependencies, tools):
                source = base / name
                if source.is_file():
                    dest = directory / name
                    shutil.copy2(source, dest)
                    pending.append(dest)
                    break
            else:
                require((system / name).is_file(), f"Missing DLL {name}, needed by {binary.name}")
    placebos = [p.name for p in directory.glob("libplacebo*.dll")]
    require(len(placebos) == 1, "Expected exactly one bundled libplacebo DLL")
    return placebos[0]


def msvc_import(dll, directory, execute):
    data = output("objdump", "-p", dll, errors="replace")
    table = data.partition("[Ordinal/Name Pointer] Table")[2].lstrip()
    symbols = []
    for line in table.splitlines():
        if not line.strip():
            break
        if m := re.fullmatch(r"\s*\[\s*\d+\]\s+(?:\+base\[\s*\d+\]\s+[0-9a-fA-F]+\s+)?(\w+)", line):
            symbols.append(m[1])
    require(bool(symbols), f"No named PE exports for {dll.name}")
    name = re.sub(r"-2$", "", dll.stem)
    definition = directory / (name + ".def")
    definition.write_text(f"LIBRARY {dll.name}\nEXPORTS\n" + "\n".join(symbols) + "\n", encoding="ascii")
    execute([tool("lib.exe", msvc=True), "/nologo", "/machine:x64", f"/def:{definition}",
             f"/out:{directory / (name + '.lib')}"])
    # lib.exe also writes a linker scratch output, not part of this SDK.
    extra = directory / (name + ".exp")
    extra.unlink(missing_ok=True)


def patched_app_source(mpv, run, patch, execute, master, civetweb=None):
    modified = run / "app-mpv-src"
    execute(["git", "clone", "--local", "--no-hardlinks", "--no-checkout", mpv, modified])
    execute(["git", "-C", modified, "checkout", "--detach", master["repositories"]["mpv-src"]])
    render_files = (("video/out/gpu_next/video.c", "video/out/gpu_next/hdr210.inc")
                    if master["client_api"] == "2.7" else
                    ("video/out/vo_gpu_next.c", "video/out/vo_gpu_next_hdr210.inc"))
    require(git(modified, "rev-parse", "HEAD") == master["repositories"]["mpv-src"],
            "Unexpected staged Windows source SHA")
    execute(["git", "-C", modified, "apply", "--check", patch])
    execute(["git", "-C", modified, "apply", patch])
    require(set(git(modified, "diff", "--name-only").splitlines()) == set(render_files),
            "Fly patch changed unexpected paths")
    require("hdr210-show-labels" in (modified / render_files[0]).read_text(encoding="utf-8"),
            "Fly patch was not applied")
    if civetweb:
        civetweb(modified)
    else:
        shutil.copytree(mpv / "subprojects/cinema-civetweb", modified / "subprojects/cinema-civetweb",
                        ignore=shutil.ignore_patterns(".git"))
    return modified


def build_app_sdk(mpv, run, gpu_sdk, deps, env, backend, fly_patch, execute, *,
                  lockfile=LOCKFILE, runtime_sources=None, civetweb=None, dependency_lock=None,
                  jobs=None, runtime_build=None):
    master = json.loads(lockfile.read_text(encoding="utf-8"))
    dependency_pins = master["windows"].get("runtime_dependencies")
    require(not dependency_pins or runtime_sources, "Pinned runtime requires source roots")
    patch_sha = sha(fly_patch) if fly_patch else None
    if fly_patch:
        require(backend == "d3d11", "FlyNarwhal x64 consumer requires D3D11")
        require(patch_sha == master["windows"]["fly_label_patch_sha256"], "Fly consumer patch SHA mismatch")
    source = patched_app_source(mpv, run, fly_patch, execute, master, civetweb) if fly_patch else mpv
    build = run / "app-mpv-build"
    flags = ["-Dlibmpv=true", "-Dcplayer=false", "-Ddefault_library=shared", "-Dlua=lua52",
             "-Dd3d11=enabled", "-Dd3d-hwaccel=enabled", "-Dhdr210=enabled", f"-Dhdr210-sdk={gpu_sdk}",
             "-Dvulkan=" + ("enabled" if backend == "vulkan" else "disabled")]
    execute(["meson", "setup", build, source, "--native-file", run / "native.ini",
             "--wrap-mode=nodownload", "--buildtype=release", *flags], env=env)
    execute(["ninja", "-C", build, *([] if jobs is None else ["-j", str(jobs)]),
             "libmpv-2.dll"], env=env)

    root = run / "app-sdk"
    bin_dir, lib_dir, include_dir, notices = (root / direction for direction in ("bin", "lib", "include", "licenses"))
    for direction in (bin_dir, lib_dir, include_dir, notices):
        direction.mkdir(parents=True)
    shutil.copy2(build / "libmpv-2.dll", bin_dir)
    shutil.copy2(gpu_sdk / "bin/libmadvr.dll", bin_dir)
    shutil.copy2(build / "libmpv.dll.a", lib_dir)
    shutil.copy2(gpu_sdk / "lib/libmadvr.dll.a", lib_dir)
    shutil.copytree(source / "include/mpv", include_dir / "mpv")
    for header in (gpu_sdk / "include").glob("hdr210*.h"):
        shutil.copy2(header, include_dir)
    for src, name in ((mpv / "LICENSE.LGPL", "mpv-LGPL"),
                      (mpv / "LICENSE.GPL", "mpv-GPL"),
                      (mpv / "subprojects/cinema-civetweb/LICENSE.md", "CivetWeb"),
                      (gpu_sdk / "share/doc/libmadvr/LICENSE.LGPL", "libmadvr-LGPL")):
        shutil.copy2(src, notices / name)
    # Use the same MSYS2 package-root notices as the supplied dependency set.
    package_notices = deps / "share/licenses"
    if package_notices.is_dir():
        if dependency_pins:
            for notice in sorted(package_notices.rglob("*")):
                if notice.is_file():
                    name = "ucrt64-" + "-".join(notice.relative_to(package_notices).parts)
                    require(not (notices / name).exists(), f"Duplicate SDK notice filename: {name}")
                    shutil.copy2(notice, notices / name)
        else:
            shutil.copytree(package_notices, notices / "ucrt64")

    placebo = windows_closure(bin_dir, deps / "bin")
    runtime_meta = {}
    if dependency_pins:
        want = dependency_pins["libplacebo"]["dll"]
        require(placebo == want, f"Wrong pinned Windows libplacebo ABI: {placebo}")
        for dll in ("libmpv-2.dll", "libmadvr.dll", "avfilter-12.dll"):
            imports = {n.lower() for n in import_libraries(bin_dir / dll)}
            require({n for n in imports if n.startswith("libplacebo-")} == {want},
                    f"{dll} does not link exclusively to {want}")
        for key, name, notice in (("libplacebo", "LICENSE", "libplacebo-LGPL"),
                                  ("ffmpeg", "COPYING.GPLv3", "FFmpeg-GPLv3")):
            source_repo = runtime_sources[key]
            require(git(source_repo, "rev-parse", "HEAD") == dependency_pins[key]["git_commit"],
                    f"Wrong source revision for dependency: {key}")
            shutil.copy2(source_repo / name, notices / notice)
        runtime_meta = {"runtime_dependencies": dependency_pins, "runtime_build": runtime_build}
    for dll in ("libmpv-2.dll", "libmadvr.dll"):
        msvc_import(bin_dir / dll, lib_dir, execute)

    publish_manifest(root, schema=1, platform="windows-x64", backend=backend,
                     consumer="flynarwhal" if fly_patch else "generic", patch_sha256=patch_sha,
                     engine=master["repositories"], engine_lock_sha256=sha(lockfile),
                     client_api=master["client_api"], libplacebo=[placebo] if dependency_pins else placebo,
                     tools={n: output(n, "--version").splitlines()[0]
                            for n in ("gcc", "cmake", "ninja", "meson", "objdump")},
                     dependency_lock_sha256=sha(dependency_lock or Path(__file__).with_name("packages.json")),
                     meson=flags[:7] + [flags[-1]], private=True, **runtime_meta)
    execute(probe_command(root, lockfile), env=clean_probe_env(), timeout=45, cwd=root)
    archive = run / ("mpv-dev-x86_64.7z" if fly_patch else f"mpv-sdk-win-x64-{backend}.7z")
    seven = tool("7z.exe")
    execute([seven, "a", "-t7z", "-mx=5", archive, "bin", "lib", "include", "licenses", "manifest.json"], cwd=root)
    execute([seven, "t", archive], cwd=run)
    (run / f"{archive.name}.sha256").write_text(f"{sha(archive)}  {archive.name}\n", encoding="ascii")
    return {"manifest": str((root / 'manifest.json').relative_to(run)),
            "sha256": {archive.name: sha(archive)}}
