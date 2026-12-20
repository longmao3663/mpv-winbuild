#!/usr/bin/env python3
"""Produce the Linux HDR210 desktop player and native app SDK in one clean build."""
import argparse
import json
import os
from pathlib import Path
import platform
import re
import shutil
import subprocess
import sys
import tarfile
from tempfile import TemporaryDirectory

from dual_artifacts import (LOCKFILE, MASTER, clean_probe_env, output,
                            probe_command, publish_manifest, require, sha)
from linux_standalone import CONFIG, LAUNCHER, retrofit, source_assets, verify_archive

HERE = Path(__file__).resolve().parent
PLACEBO = MASTER["linux"]["libplacebo_soname"]
CIVET = json.loads((HERE / "sources.lock.json").read_text(encoding="utf-8"))["civetweb"]
FLY_EXTRAS = ("libdisplay-info.so.1", "libXpresent.so.1")
FLY_PIN_ANCESTRY = {
    "mpv-src-base": "4eb69d2bd30bc28a5c15d75c87f0b876ac8322fa",
    "mpv-src-rgb1": "22f2229383db1b3db15cdafc038d8a76ed425bac",
    "mpv-src-hdr2": "6352c1baf14532217b29105c05904f74d56a07ff",
    "hdr210-gpu-base": "f90113fb6b727c4ab49c826e92313326f3b11b86",
    "hdr210-gpu-hdr2": "994a705e0b71141ab640bae6746bf6146928dbb3",
}
NON_PORTABLE_PATTERNS = re.compile(r"^(ld-linux|lib(glibc|c|m|pthread|dl|rt|resolv|gcc_s|stdc\+\+|vulkan|gbm|"
                                   r"drm[^.]*)\.so\.|lib(EGL|GLX|GLdispatch|GL|GLESv[12])\.so\.)")
PLATFORM_PREFIXES = tuple(Path(x).resolve() for x in ("/lib", "/usr/lib"))


def check_src(path, name):
    require(output("git", "-C", path, "rev-parse", "HEAD") == MASTER["repositories"][name],
            f"{name} does not match engine-master.lock.json")
    require(not output("git", "-C", path, "status", "--porcelain", "-uno"), f"{name} has tracked edits")


def civetweb(path):
    sub = path / "subprojects/cinema-civetweb"
    require(output("git", "-C", sub, "rev-parse", "HEAD") == CIVET
            and not output("git", "-C", sub, "status", "--porcelain", "-uno"),
            "Provide a clean pinned CivetWeb: meson subprojects download cinema-civetweb")
    require(sha(sub / "meson.build") ==
            sha(path / "subprojects/packagefiles/cinema-civetweb/meson.build"),
            "CivetWeb wrapper patch mismatch")


def link_map(binary, env, logger=None):
    text = output("ldd", "-r", binary, env=env, stderr=subprocess.STDOUT)
    if logger:
        logger.write_text(text + "\n", encoding="utf-8")
    require("not found" not in text and "undefined symbol" not in text, f"Unresolved ELF dependency:\n{text}")
    out = {}
    for line in text.splitlines():
        if match := re.match(r"\s*(\S+)\s+=>\s+(/.+)\s+\(0x[0-9a-f]+\)$", line, re.I):
            out[match[1]] = Path(match[2]).resolve(strict=True)
    return out


def app_lock(root):
    """Compatibility manifest for the FlyNarwhal Linux packager, not a render-mode claim."""
    subset = [*sorted((root / "include/mpv").glob("*.h")),
              *(root / "lib" / name for name in ("libmpv.so.2", "libmadvr.so", PLACEBO, *FLY_EXTRAS))]
    payload = {**MASTER["repositories"], **FLY_PIN_ANCESTRY, "libplacebo": MASTER["linux"]["libplacebo"],
               "profile": "linux-x86_64-p3-p4-hdr2-master",
               "sha256": {p.relative_to(root).as_posix(): sha(p) for p in subset}}
    (root / "fly-perf-mpv.json").write_text(json.dumps(payload, sort_keys=True, indent=2) + "\n",
                                            encoding="utf-8")


def reloc_pc(root):
    lib = root / "lib"
    pc = lib / "pkgconfig"
    pc.mkdir(exist_ok=True)
    (lib / "libmpv.so").symlink_to("libmpv.so.2")
    (pc / "mpv.pc").write_text("""prefix=${pcfiledir}/../..
libdir=${prefix}/lib
includedir=${prefix}/include

Name: mpv
Description: HDR210 mpv client library
Version: 2.6.0
Libs: -L${libdir} -lmpv
Cflags: -I${includedir}
""", encoding="ascii")


def copy_runtime(root, binary, build_links, shared, extra, execute, log):
    destination = root / "lib"
    destination.mkdir(exist_ok=True)
    for name, file in shared.items():
        target = destination / name
        if target.exists() or target.is_symlink():
            target.unlink()  # Only the newly installed output tree is writable.
        shutil.copyfile(file, target)
    # Use a defined desktop host baseline. Never ship the graphics driver/ICD,
    # glibc, libstdc++ or an accidentally found compiler runtime.
    for name, file in build_links.items():
        require(re.fullmatch(r"[\w.+-]+\.so(?:\.[\w.+-]+)?", name), f"Unexpected ELF SONAME: {name}")
        if name in shared or name == "libmpv.so.2" or NON_PORTABLE_PATTERNS.match(name) or name.startswith("libplacebo.so."):
            # The host FFmpeg may itself need an older placebo SONAME. Only
            # bundle the exact named version linked directly by our engines.
            # Meson may pin a build-time Vulkan/GL loader via RUNPATH. Do
            # not stage it. The clean relocated ldd -r below requires the
            # target OS copy to satisfy every needed symbol instead.
            continue
        system = any(file.is_relative_to(prefix) for prefix in PLATFORM_PREFIXES)
        if name in extra or not system:
            target = destination / name
            if not target.exists():
                shutil.copyfile(file, target)
    require(all((destination / name).is_file() for name in extra), "Expected Linux runtime dependency missing")
    rpath = "$ORIGIN/../lib" if binary.parent.name == "bin" else "$ORIGIN"
    execute(["patchelf", "--force-rpath", "--set-rpath", rpath, binary])
    local = link_map(binary, clean_probe_env(), log)
    for package_file in destination.iterdir():
        if package_file.is_file() and package_file.name in local:
            require(package_file.resolve() == local[package_file.name],
                    f"ELF loader selected different {package_file.name}")
    require(all(local.get(name) == (destination / name).resolve() for name in shared),
            "ELF loader did not select the paired libmadvr/libplacebo")
    require(all(v.is_relative_to(root) or any(v.is_relative_to(p) for p in PLATFORM_PREFIXES)
                for v in local.values()), "ELF loader leaked a development-only path")


def make_tar(root, archive):
    with tarfile.open(archive, "x:gz", format=tarfile.PAX_FORMAT) as bundle:
        bundle.add(root, arcname=root.name)
    archive.with_suffix(archive.suffix + ".sha256").write_text(
        f"{sha(archive)}  {archive.name}\n", encoding="ascii")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("source-root", "output", "libplacebo-sdk", "libplacebo-license"):
        parser.add_argument("--" + name, required=True, type=Path)
    parser.add_argument("--dependency-notices", type=Path,
                        help="optional directory of matching licenses for separately bundled libraries")
    parser.add_argument("--vulkan-headers", type=Path)
    parser.add_argument("--lua-include", type=Path)
    parser.add_argument("--runtime-search-dir", action="append", default=[], type=Path,
                        help="explicit additional ELF runtime directory (repeatable); exclude system/toolchain copies")
    parser.add_argument("--wayland", choices=("enabled", "disabled"), default="enabled")
    parser.add_argument("--jobs", type=int, default=2)
    parser.add_argument("--clip", type=Path, help="optional short offscreen player decode smoke")
    args = parser.parse_args()
    require(platform.system() == "Linux" and platform.machine() == "x86_64", "Requires Linux x86-64")
    require(args.jobs > 0, "--jobs must be positive")
    if args.wayland == "enabled":
        scanner = re.search(r"(\d+)\.(\d+)", output("wayland-scanner", "--version", stderr=subprocess.STDOUT))
        require(scanner and tuple(map(int, scanner.groups())) >= (1, 23),
                "Wayland needs wayland-scanner >= 1.23 on PATH")
    sources = args.source_root.resolve(strict=True)
    mpv, hdr = (sources / key for key in ("mpv-src", "hdr210-gpu"))
    for path, name in ((mpv, "mpv-src"), (hdr, "hdr210-gpu")):
        check_src(path, name)
    civetweb(mpv)
    placebo = args.libplacebo_sdk.resolve(strict=True)
    actual_version = output("pkg-config", "--modversion", "libplacebo")
    require(actual_version == MASTER["linux"]["libplacebo"]
            and output("pkg-config", "--variable=pl_has_vulkan", "libplacebo") == "1",
            "The selected pkg-config path must supply the locked Vulkan libplacebo")
    placebo_lib = (placebo / "lib" / PLACEBO).resolve(strict=True)
    require((Path(output("pkg-config", "--variable=libdir", "libplacebo")) / PLACEBO).resolve()
            == placebo_lib, "SDK and pkg-config select different libplacebo objects")
    require(args.libplacebo_license.is_file(), "Provide the exact libplacebo license file")
    dep_notices = ()
    if args.dependency_notices:
        args.dependency_notices = args.dependency_notices.resolve(strict=True)
        require(args.dependency_notices.is_dir(), "Dependency notices must be a directory")
        candidates = list(args.dependency_notices.rglob("*"))
        require(all(not p.is_symlink() and (p.is_dir() or any(
                    word in p.name.lower() for word in ("copyright", "license", "copying", "notice")))
                    for p in candidates), "Only matching legal notices may be staged")
        dep_notices = tuple(p.relative_to(args.dependency_notices).as_posix()
                            for p in candidates if p.is_file())
    out = args.output.absolute()
    require(not out.exists() and not out.is_symlink(), "Build output must be new")
    out.mkdir(parents=True, mode=0o700)
    out = out.resolve()
    log = out / "build.log"

    def execute(cmd, **kwargs):
        args = [str(x) for x in cmd]
        print(" ".join(args[:4]), flush=True)
        with log.open("ab") as stream:
            stream.write(("\n> " + repr(args) + "\n").encode())
            stream.flush()
            subprocess.run(args, stdout=stream, stderr=subprocess.STDOUT, check=True, **kwargs)

    env = dict(os.environ)
    sdk = out / "gpu-sdk"
    build = out / "gpu-build"
    compile_flags = ["-DHDR210_ENABLE_D3D11=OFF", "-DHDR210_ENABLE_VULKAN=ON",
                     "-DHDR210_VK_P3=ON", "-DHDR210_VK_P4=ON"]
    if args.vulkan_headers:
        compile_flags.append(f"-DHDR210_VULKAN_INCLUDE_DIR={args.vulkan_headers.resolve(strict=True)}")
    if args.lua_include:
        lua = args.lua_include.resolve(strict=True)
        require((lua / "lua.h").is_file(), "Missing lua.h")
        env["CPATH"] = os.pathsep.join(x for x in (str(lua), env.get("CPATH")) if x)
    execute(["cmake", "-S", hdr, "-B", build, "-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release",
             f"-DLIBPLACEBO_SDK={placebo}", f"-DCMAKE_INSTALL_PREFIX={sdk}", *compile_flags], env=env)
    execute(["cmake", "--build", build, "--parallel", args.jobs], env=env)
    search = [str(sdk / "lib"), str(placebo / "lib"),
              *(str(p.resolve(strict=True)) for p in args.runtime_search_dir)]
    # Separate the toolchain's build-time loader (e.g. local DXC) from the
    # runtime library selection. Never let a sysroot/toolchain change what we package.
    runtime = dict(clean_probe_env(), LD_LIBRARY_PATH=os.pathsep.join(search))
    env["LD_LIBRARY_PATH"] = os.pathsep.join(x for x in (*search, env.get("LD_LIBRARY_PATH")) if x)
    execute(["ctest", "--test-dir", build, "--no-tests=error", "--output-on-failure"], env=env)
    execute(["cmake", "--install", build], env=env)

    # Patch one shared staging copy before packaging. CLI and SDK consume it byte for byte.
    shared_root = out / "shared"
    shared_root.mkdir()
    common_gpu = shared_root / "libmadvr.so"
    shutil.copyfile(sdk / "lib/libmadvr.so", common_gpu)
    execute(["patchelf", "--force-rpath", "--set-rpath", "$ORIGIN", common_gpu])
    shared = {common_gpu.name: common_gpu, PLACEBO: placebo_lib}
    flags = ["-Ddefault_library=shared", "-Dhdr210=enabled", f"-Dhdr210-sdk={sdk}",
             "-Dvulkan=enabled", "-Dx11=enabled", "-Ddrm=enabled", "-Dvaapi=enabled",
             "-Dvaapi-drm=enabled", "-Dvaapi-wayland=disabled", "-Dgl=enabled", "-Dplain-gl=enabled",
             "-Dvdpau=disabled", "-Duchardet=disabled", "-Dlibbluray=enabled", "-Dpulse=enabled",
             "-Ddvdnav=disabled", "-Ddvda=disabled", "-Dmanpage-build=disabled", "-Dhtml-build=disabled",
             "-Dpdf-build=disabled", "-Dtests=false"]
    presets = {
        "standalone": ["-Dcplayer=true", "-Dlibmpv=false", "-Dlua=luajit", "-Dwayland=" + args.wayland],
        "app-sdk": ["-Dcplayer=false", "-Dlibmpv=true", "-Dlua=disabled", "-Dwayland=disabled"]
    }
    for name, switches in presets.items():
        root = out / name
        meson = out / (name + "-build")
        execute(["meson", "setup", meson, mpv, "--wrap-mode=nodownload", "--buildtype=release",
                 f"--prefix={root}", "--libdir=lib", "--bindir=bin", "--sysconfdir=etc", *flags, *switches],
                env=env)
        execute(["meson", "compile", "-C", meson, "-j", args.jobs], env=env)
        execute(["meson", "install", "-C", meson, "--no-rebuild"], env=env)
        cli = name == "standalone"
        if cli:
            binary = root / "bin/mpv"
            build_binary = meson / "mpv"
            extra = (*FLY_EXTRAS, "libluajit-5.1.so.2")
        else:
            soname = root / "lib/libmpv.so.2"
            require(soname.is_symlink(), "Missing versioned app libmpv SONAME")
            real = soname.resolve(strict=True)
            soname.unlink()
            real.rename(soname)
            unversioned = root / "lib/libmpv.so"
            if unversioned.is_symlink():
                unversioned.unlink()
            binary = soname
            build_binary = meson / "libmpv.so.2"
            extra = FLY_EXTRAS
        linked = link_map(build_binary, runtime, out / (name + "-build-ldd.log"))
        require(linked.get(PLACEBO) == placebo_lib, "mpv was built against a different libplacebo")
        copy_runtime(root, binary, linked, shared, extra, execute, out / (name + "-ldd.log"))

        notices = root / "licenses"
        notices.mkdir()
        for file, dest in ((args.libplacebo_license, "libplacebo"),
                           (sdk / "share/doc/libmadvr/LICENSE.LGPL", "libmadvr-LGPL"),
                           (mpv / "LICENSE.GPL", "mpv-GPL"), (mpv / "LICENSE.LGPL", "mpv-LGPL")):
            shutil.copy2(file, notices / dest)
        if args.dependency_notices:
            shutil.copytree(args.dependency_notices, notices / "dependencies")
        if cli:
            shutil.copy2(mpv / "subprojects/cinema-civetweb/LICENSE.md", notices / "CivetWeb")
            config = root / "portable_config"
            shutil.copytree(root / "etc/mpv", config)
            (config / "mpv.conf").write_bytes(CONFIG)
            launcher = root / "run-mpv.sh"
            launcher.write_bytes(LAUNCHER)
            launcher.chmod(0o755)
            retrofit(root, source_assets(mpv), dep_notices=dep_notices, legacy=False)
        else:
            for header in (sdk / "include").glob("hdr210*.h"):
                shutil.copy2(header, root / "include")
            reloc_pc(root)
            app_lock(root)

        metadata = ({"linux_portable_contract": 2, "packager_revision":
                     output("git", "-C", HERE, "rev-parse", "HEAD")} if cli else {})
        publish_manifest(root, schema=1, platform="linux-x86_64", backend="vulkan",
                         consumer="generic", product=name, engine=MASTER["repositories"],
                         engine_lock_sha256=sha(LOCKFILE), client_api=MASTER["client_api"],
                         libplacebo=PLACEBO, libplacebo_sha256=sha(placebo_lib),
                         shader_test_profile="P3/P4",
                         meson=[f for f in flags if not f.startswith("-Dhdr210-sdk=")] + switches,
                         tools={n: output(n, "--version", env=env).splitlines()[0]
                                for n in ("gcc", "cmake", "ninja", "meson", "dxc", "spirv-val")},
                         ffmpeg=output("pkg-config", "--modversion", "libavcodec"), private=True,
                         **metadata)
        if not cli:
            execute(probe_command(root), env=clean_probe_env(), cwd=root, timeout=45)
        archive = out / f"mpv-hdr210-linux-x64-{name}.tar.gz"
        if cli:
            # The last gate exercises the archive, not the clean build tree.
            # Use a sibling staging directory so a failed verification leaves no release archive.
            with TemporaryDirectory(prefix=".linux-cli-", dir=out) as temp:
                staged = Path(temp) / archive.name
                make_tar(root, staged)
                verify_archive(staged, mpv, args.clip, dep_notices)
                archive.hardlink_to(staged)
                staged.with_suffix(staged.suffix + ".sha256").rename(
                    archive.with_suffix(archive.suffix + ".sha256"))
        else:
            make_tar(root, archive)
    require(sha(out / "standalone/lib/libmadvr.so") == sha(out / "app-sdk/lib/libmadvr.so"),
            "Products do not contain the same libmadvr")
    for path, name in ((mpv, "mpv-src"), (hdr, "hdr210-gpu")):
        check_src(path, name)
    print(f"Verified both products in {out}")


if __name__ == "__main__":
    main()
