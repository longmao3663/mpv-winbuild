#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Unified Linux x86_64 CB1/native/HDR210 builder (qa / full), standalone stager, and publish gate."""
import argparse
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True

HERE = Path(__file__).resolve().parent
spec = importlib.util.spec_from_file_location("native_build", HERE / "build-dv-linux.py")
native = importlib.util.module_from_spec(spec)
spec.loader.exec_module(native)


def load_profile_lock(profile: str):
    lock_name = "cb1-full.lock.json" if profile == "full" else "cb1-development.lock.json"
    lock_path = HERE / lock_name
    lock = json.loads(lock_path.read_text(encoding="utf-8"))
    ff_rel = lock["integration"].get(
        "ffmpeg_profile_path",
        "dv-qa/ffmpeg-full-profile.json" if profile == "full" else "dv-qa/ffmpeg-profile.json",
    )
    ff_profile_path = HERE / ff_rel
    if hashlib.sha256(ff_profile_path.read_bytes()).hexdigest() != lock["integration"]["ffmpeg_profile_sha256"]:
        raise RuntimeError(f"{profile} FFmpeg build options do not match locked profile")
    ff_options = json.loads(ff_profile_path.read_text(encoding="utf-8"))["ffmpeg_options"]
    return lock_path, lock, ff_options


def run(*argv, env=None, cwd=None):
    return native.run(argv, env=env, cwd=cwd)


def prepend_env_paths(env, key, paths):
    existing = [p for p in env.get(key, "").split(os.pathsep) if p]
    ordered = []
    for item in [str(p) for p in paths if p] + existing:
        if item not in ordered:
            ordered.append(item)
    env[key] = os.pathsep.join(ordered)


def first_existing(*candidates):
    for candidate in candidates:
        if candidate and Path(candidate).exists():
            return Path(candidate).resolve(strict=True)
    return None


def clean_loader_env(base_env=None):
    env = dict(os.environ if base_env is None else base_env)
    for key in ("LD_LIBRARY_PATH", "LD_PRELOAD", "LIBMPV_LIBRARY_PATH"):
        env.pop(key, None)
    env["LC_ALL"] = "C"
    return env


def check_source(root, lock):
    src = {}
    for name, info in lock["source"].items():
        if not info.get("revision"):
            raise RuntimeError(f"unqualified revision: {name}")
        repo = root / info["path"]
        native.verify_git(repo, info["revision"])
        if "tree" in info and native.out("git", "-C", repo, "rev-parse", "HEAD^{tree}") != info["tree"]:
            raise RuntimeError(f"{name}: source tree mismatch")
        src[name] = repo
    for path, rev in lock["libplacebo_submodules"].items():
        native.verify_git(src["libplacebo"] / path, rev)
    return src


def configure_engine_env(root, out_dir, ff, lp, core, hdr, rpath_link):
    env = os.environ.copy()
    tc = root / "deps/toolchains"
    tmp_dir = out_dir / "tmp"
    tmp_dir.mkdir(parents=True, exist_ok=True)
    env["TMPDIR"] = str(tmp_dir)
    prepend_env_paths(env, "PATH", [
        ff / "bin",
        first_existing(tc / "host-tools/bin"),
        first_existing(root / "deps/sysroot/usr/bin"),
        first_existing(tc / "mpv/sysroot/usr/bin"),
        first_existing(tc / "wayland/bin"),
        first_existing(Path.home() / ".local/bin"),
    ])
    prepend_env_paths(env, "PKG_CONFIG_PATH", [
        core / "lib/pkgconfig",
        lp / "lib/pkgconfig",
        ff / "lib/pkgconfig",
        first_existing(tc / "gles/pc"),
        first_existing(root / "deps/pc"),
        first_existing(tc / "mpv/pc"),
        first_existing(tc / "wayland/lib/pkgconfig"),
        first_existing(tc / "wayland/share/pkgconfig"),
    ])
    prepend_env_paths(env, "LD_LIBRARY_PATH", [
        hdr / "lib" if hdr else None,
        lp / "lib",
        ff / "lib",
        first_existing(tc / "mpv/sysroot/usr/lib/x86_64-linux-gnu"),
        first_existing(tc / "wayland/lib"),
        first_existing(tc / "display-info/usr/lib/x86_64-linux-gnu"),
    ])
    if rpath_link:
        linkdir = rpath_link.resolve(strict=True)
        env["LDFLAGS"] = f"-Wl,-rpath-link,{linkdir} " + env.get("LDFLAGS", "")
    # Keep git short-hash formatting deterministic across partial/shallow/full clones.
    env["GIT_CONFIG_COUNT"] = "1"
    env["GIT_CONFIG_KEY_0"] = "core.abbrev"
    env["GIT_CONFIG_VALUE_0"] = "10"
    return env


def build_ffmpeg(src_ff, build_dir, prefix, vk_headers, ff_options, jobs, env, sysroot=None):
    build_dir.mkdir(parents=True, exist_ok=True)
    extra_cflags = [f"-I{vk_headers}"]
    extra_ldflags = []
    if sysroot:
        inc = sysroot / "usr/include"
        lib = sysroot / "usr/lib/x86_64-linux-gnu"
        if inc.is_dir():
            extra_cflags.append(f"-I{inc}")
        if lib.is_dir():
            extra_ldflags.append(f"-L{lib}")
    args = [src_ff / "configure", f"--prefix={prefix}", *ff_options,
            f"--extra-cflags={' '.join(extra_cflags)}"]
    if extra_ldflags:
        args.append(f"--extra-ldflags={' '.join(extra_ldflags)}")
    run(*args, cwd=build_dir, env=env)
    run("make", f"-j{jobs}", cwd=build_dir, env=env)
    run("make", "install", cwd=build_dir, env=env)


def build_libplacebo(src_lp, build_dir, prefix, vk_headers, vulkan_sdk, compiler_sdk, jobs, env):
    lp_env = env.copy()
    opts = [
        "-Dvulkan=enabled", "-Dvk-proc-addr=enabled", "-Dopengl=enabled",
        "-Dd3d11=disabled", "-Dlcms=enabled", "-Ddovi=enabled", "-Dlibdovi=disabled",
        "-Dglslang=enabled", "-Dshaderc=disabled", "-Dunwind=disabled",
        "-Dxxhash=disabled", "-Ddemos=false", "-Dtests=true", "-Dprefer_static=false",
    ]
    if vulkan_sdk:
        opts.append(f"-Dvulkan-sdk={vulkan_sdk.resolve(strict=True)}")
    cflags = f"-I{vk_headers}"
    if compiler_sdk:
        sdk = compiler_sdk.resolve(strict=True)
        cflags += f" -I{(sdk / 'usr/include').resolve(strict=True)}"
        libdir = (sdk / "usr/lib/x86_64-linux-gnu").resolve(strict=True)
        lib = f"-L{libdir}"
        lp_env["LIBRARY_PATH"] = os.pathsep.join(
            str(x) for x in (libdir, lp_env.get("LIBRARY_PATH")) if x)
        opts.extend([f"-Dc_link_args={lib}", f"-Dcpp_link_args={lib}"])
    opts.extend([f"-Dc_args={cflags}", f"-Dcpp_args={cflags}"])
    native.meson_build(src_lp, build_dir, prefix, opts, lp_env, jobs, clearcache=True)


def build_cb1_core(src_cb1, build_dir, prefix, ff, lp, stock_ff_inc, jobs, run_core_tests, env):
    run("cmake", "-S", src_cb1, "-B", build_dir, "-G", "Ninja",
        "-DCMAKE_BUILD_TYPE=Release", f"-DCMAKE_INSTALL_PREFIX={prefix}", "-DCMAKE_INSTALL_LIBDIR=lib",
        f"-DCMAKE_PREFIX_PATH={ff};{lp}",
        "-DCB1_INSTALL_SDK=ON", "-DCB1_BUILD_TESTS=ON", "-DCB1_PORT_TESTS=ON",
        f"-DCB1_PORT_STOCK_INCLUDE={stock_ff_inc.resolve(strict=True)}",
        "-DCB1_ENABLE_HDR10_AI=OFF", env=env)
    run("cmake", "--build", build_dir, "--parallel", jobs, env=env)
    run("ctest", "--test-dir", build_dir, "--output-on-failure",
        "-R", "cb1_sdk_host_contract|trim_contract|ffmpeg_port_abi|ffmpeg_port_stock_header_rejected", env=env)
    if run_core_tests:
        run("ctest", "--test-dir", build_dir, "--output-on-failure", env=env)
    run("cmake", "--install", build_dir, env=env)


def build_hdr210(hdr_src, build_dir, prefix, lp, vk_headers, dxc, spirv_val, spirv_dis, jobs, env):
    run("cmake", "-S", hdr_src.resolve(strict=True), "-B", build_dir, "-G", "Ninja",
        "-DCMAKE_BUILD_TYPE=Release", f"-DCMAKE_INSTALL_PREFIX={prefix}",
        "-DHDR210_ENABLE_D3D11=OFF", "-DHDR210_ENABLE_VULKAN=ON",
        "-DHDR210_VK_P3=ON", "-DHDR210_VK_P4=ON",
        f"-DLIBPLACEBO_SDK={lp.resolve(strict=True)}",
        f"-DHDR210_VULKAN_INCLUDE_DIR={vk_headers.resolve(strict=True)}",
        f"-DHDR210_DXC_EXECUTABLE={dxc.resolve(strict=True)}",
        f"-DHDR210_SPIRV_VAL_EXECUTABLE={spirv_val.resolve(strict=True)}",
        f"-DHDR210_SPIRV_DIS_EXECUTABLE={spirv_dis.resolve(strict=True)}", env=env)
    run("cmake", "--build", build_dir, "--parallel", jobs, env=env)
    run("ctest", "--test-dir", build_dir, "--output-on-failure", env=env)
    run("cmake", "--install", build_dir, env=env)


def build_mpv_variant(src_mpv, build_dir, prefix, hdr, rpath_link, embedded, jobs, env, integration, ff_bin=None, clearcache=False):
    civet = src_mpv / "subprojects/cinema-civetweb"
    native.verify_git(civet, integration["civetweb"])
    if (civet / "meson.build").read_bytes() != (src_mpv / "subprojects/packagefiles/cinema-civetweb/meson.build").read_bytes():
        raise RuntimeError("CivetWeb wrapper mismatch")
    mpv_env = env.copy()
    if ff_bin:
        ff_bin_str = str(ff_bin)
        parts = [p for p in mpv_env.get("PATH", "").split(os.pathsep) if p and p != ff_bin_str]
        mpv_env["PATH"] = os.pathsep.join(parts)
    opts = [
        "-Dcb1-adapter=enabled", "-Dgpl=true", "-Ddefault_library=shared",
        "-Dhdr210=enabled", f"-Dhdr210-sdk={hdr}", "-Dvulkan=enabled", "-Dx11=enabled", "-Dwayland=enabled",
        "-Ddrm=enabled", "-Dvaapi=enabled", "-Dvaapi-drm=enabled", "-Dvaapi-wayland=disabled",
        "-Dgl=enabled", "-Dgl-x11=disabled", "-Dplain-gl=enabled", "-Dvdpau=disabled", "-Duchardet=disabled",
        "-Dlibbluray=enabled", "-Dalsa=enabled", "-Dpulse=enabled", "-Ddvdnav=disabled", "-Ddvda=disabled",
        "-Dlibmpv=true", f"-Dcplayer={str(not embedded).lower()}",
        "-Dlua=disabled" if embedded else "-Dlua=luajit",
        "-Dlcms2=enabled", "-Dlibavdevice=enabled",
        "-Dmanpage-build=disabled", "-Dhtml-build=disabled", "-Dpdf-build=disabled",
        f"-Dtests={str(not embedded).lower()}",
    ]
    if rpath_link:
        opts.append(f"-Dc_link_args=-Wl,-rpath-link,{rpath_link.resolve(strict=True)}")
    native.meson_build(src_mpv, build_dir, prefix, opts, mpv_env, jobs, clearcache=clearcache)


def atomic_swap_dir(src_new: Path, target: Path):
    backup = None
    if target.exists():
        backup = target.with_name(f"{target.name}.prev.{os.getpid()}")
        if backup.exists():
            shutil.rmtree(backup)
        target.rename(backup)
    src_new.rename(target)
    if backup and backup.exists():
        shutil.rmtree(backup)


def stage_sdk(root, out_dir, app_dir, patchelf, profile, env):
    sdk_script = (app_dir / "scripts/linux/cb1_sdk.py").resolve(strict=True)
    stage_root = out_dir / "stage"
    stage_root.mkdir(parents=True, exist_ok=True)
    tmp_stage = Path(tempfile.mkdtemp(prefix="stage-new.", dir=out_dir))
    try:
        run("python3", "-B", sdk_script, "stage", root, tmp_stage, patchelf.resolve(strict=True),
            "--out-dir", out_dir, "--profile", profile, env=env)
        clean = clean_loader_env(env)
        run("python3", "-B", sdk_script, "verify", tmp_stage / "embedded", "embedded", "--profile", profile, env=clean)
        run("python3", "-B", sdk_script, "verify", tmp_stage / "native", "native", "--profile", profile, env=clean)
    except Exception:
        shutil.rmtree(tmp_stage, ignore_errors=True)
        raise
    # Swap embedded and native independently so stage/standalone is preserved.
    for slot in ("embedded", "native"):
        atomic_swap_dir(tmp_stage / slot, stage_root / slot)
    shutil.rmtree(tmp_stage, ignore_errors=True)
    print(f"Staged and verified {profile.upper()} embedded/native SDKs at {stage_root}")


def stage_standalone(root, out_dir, patchelf, profile, env):
    standalone_script = (HERE / "linux_cb1_standalone.py").resolve(strict=True)
    stage_root = out_dir / "stage"
    stage_root.mkdir(parents=True, exist_ok=True)
    tmp_parent = Path(tempfile.mkdtemp(prefix="standalone-new.", dir=out_dir))
    tmp_dest = tmp_parent / "standalone"
    try:
        run("python3", "-B", standalone_script, "stage",
            "--root", root, "--out-dir", out_dir, "--dest", tmp_dest,
            "--patchelf", patchelf.resolve(strict=True), "--profile", profile, env=env)
        clean = clean_loader_env(env)
        run("python3", "-B", standalone_script, "verify", tmp_dest, "--profile", profile, env=clean)
        run("python3", "-B", standalone_script, "smoke", tmp_dest,
            "--profile", profile, "--scratch", out_dir / "tmp", env=clean)
    except Exception:
        shutil.rmtree(tmp_parent, ignore_errors=True)
        raise
    atomic_swap_dir(tmp_dest, stage_root / "standalone")
    shutil.rmtree(tmp_parent, ignore_errors=True)
    print(f"Staged and verified {profile.upper()} standalone portable mpv at {stage_root / 'standalone'}")


def _switch_flutter_build_cache(root: Path, app_dir: Path, profile: str):
    """Isolate Flutter's build/ cache directory per profile without symlinks."""
    live_build = app_dir / "build"
    marker_name = ".yu-linux-profile"
    target_cache = root / "out/linux-x64" / profile / "flutter-build"
    current_profile = None
    if live_build.exists():
        marker = live_build / marker_name
        current_profile = marker.read_text(encoding="utf-8").strip() if marker.is_file() else "qa"
        if current_profile != profile:
            park_dir = root / "out/linux-x64" / current_profile / "flutter-build"
            park_dir.parent.mkdir(parents=True, exist_ok=True)
            if park_dir.exists():
                shutil.rmtree(park_dir)
            live_build.rename(park_dir)
    if not live_build.exists():
        if target_cache.exists():
            target_cache.rename(live_build)
        else:
            live_build.mkdir(parents=True, exist_ok=True)
    # Pre-seed offline media_kit mimalloc archive so fresh isolated profile caches build offline.
    mimalloc_src = root / "deps/offline-archives/mimalloc-2.1.2.tar.gz"
    if mimalloc_src.is_file():
        mimalloc_dst = live_build / "linux/x64/release/mimalloc-2.1.2.tar.gz"
        if not mimalloc_dst.is_file() or mimalloc_dst.stat().st_size != mimalloc_src.stat().st_size:
            mimalloc_dst.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(mimalloc_src, mimalloc_dst)
    (live_build / marker_name).write_text(profile + "\n", encoding="utf-8")


def build_app(root, out_dir, src_mpv, app_dir, pub_cache, profile, lock_path, jobs):
    app_dir = app_dir.resolve(strict=True)
    contract_script = (app_dir / "scripts/linux/cb1_contract.py").resolve(strict=True)
    sdk_script = (app_dir / "scripts/linux/cb1_sdk.py").resolve(strict=True)
    run("python3", "-B", contract_script, "check", "--profile", profile, "--build-lock", lock_path)

    _switch_flutter_build_cache(root, app_dir, profile)

    ui_tools = (root / "deps/toolchains/ui").resolve(strict=True)
    ui_sysroot = (ui_tools / "sysroot").resolve(strict=True)
    tmp_dir = out_dir / "tmp"
    app_home = tmp_dir / "flutter-home"
    for d in (tmp_dir, app_home, app_home / ".config", app_home / ".cache", app_home / ".local/share"):
        d.mkdir(parents=True, exist_ok=True)
    stage_dir = (out_dir / "stage").resolve(strict=True)
    profile_key = f"cb1-dv-{profile}"

    app_env = os.environ.copy()
    prepend_env_paths(app_env, "PATH", [
        ui_tools / "flutter/bin",
        ui_sysroot / "usr/bin",
        first_existing(root / "deps/toolchains/host-tools/bin"),
        first_existing(Path.home() / ".local/bin"),
    ])
    app_env["HOME"] = str(app_home)
    app_env["XDG_CONFIG_HOME"] = str(app_home / ".config")
    app_env["XDG_CACHE_HOME"] = str(app_home / ".cache")
    app_env["XDG_DATA_HOME"] = str(app_home / ".local/share")
    app_env["CC"] = str(ui_sysroot / "usr/bin/clang-18")
    app_env["CXX"] = str(ui_sysroot / "usr/bin/clang++-18")
    app_env["LD_LIBRARY_PATH"] = os.pathsep.join([
        str(ui_sysroot / "usr/lib/x86_64-linux-gnu"),
        str(ui_sysroot / "usr/lib/llvm-18/lib"),
        "/usr/lib/llvm-18/lib",
    ])
    app_env["PKG_CONFIG_PATH"] = os.pathsep.join([
        str(ui_sysroot / "usr/lib/x86_64-linux-gnu/pkgconfig"),
        str(ui_sysroot / "usr/share/pkgconfig"),
        "/usr/lib/x86_64-linux-gnu/pkgconfig",
        "/usr/share/pkgconfig",
    ])
    app_env["PKG_CONFIG_SYSROOT_DIR"] = str(ui_sysroot)
    app_env["LIBRARY_PATH"] = str(ui_sysroot / "usr/lib/x86_64-linux-gnu")
    app_env["FLY_PERF_MPV_DIR"] = str(stage_dir / "embedded")
    app_env["FLY_HDR210_VULKAN_RUNTIME"] = str(stage_dir / "native")
    app_env["FLY_MPV_PROFILE"] = profile_key
    app_env["FLY_PERF_MPV_SOURCE_DIR"] = str(src_mpv.resolve(strict=True))
    app_env["CMAKE_BUILD_PARALLEL_LEVEL"] = str(jobs)
    app_env["TMPDIR"] = str(tmp_dir)
    if pub_cache:
        pub_cache_resolved = pub_cache.resolve(strict=True)
        app_env["PUB_CACHE"] = str(pub_cache_resolved)
        ft_dir = ui_tools / "flutter/packages/flutter_tools"
        ft_cfg = ft_dir / ".dart_tool/package_config.json"
        if ft_dir.is_dir() and (not ft_cfg.is_file() or str(pub_cache_resolved) not in ft_cfg.read_text(errors="ignore")):
            dart_bin = ui_tools / "flutter/bin/cache/dart-sdk/bin/dart"
            ft_env = app_env.copy()
            ft_env["FLUTTER_ROOT"] = str(ui_tools / "flutter")
            run(dart_bin, "pub", "--suppress-analytics", "--directory", ft_dir, "get", "--offline", env=ft_env)
    app_env["FLUTTER_SUPPRESS_ANALYTICS"] = "true"
    app_env["DART_SUPPRESS_ANALYTICS"] = "true"
    app_env["CI"] = "true"

    run("flutter", "pub", "get", "--offline", cwd=app_dir, env=app_env)
    run("flutter", "build", "linux", "--release", "--no-pub",
        f"--dart-define=YU_LINUX_DV_PROFILE={profile_key}", cwd=app_dir, env=app_env)

    bundle = (app_dir / "build/linux/x64/release/bundle").resolve(strict=True)
    clean = clean_loader_env(app_env)
    run("python3", "-B", sdk_script, "verify", bundle, "installed", "--profile", profile, env=clean)
    run("python3", "-B", sdk_script, "verify", bundle / "data/hdr210-vulkan", "native", "--profile", profile, env=clean)

    # Mirror verified bundle to out/linux-x64/<profile>/app/ so qa and full runnable dirs coexist cleanly.
    tmp_app = Path(tempfile.mkdtemp(prefix="app-new.", dir=out_dir))
    app_copy = tmp_app / "app"
    shutil.copytree(bundle, app_copy, symlinks=True)
    try:
        run("python3", "-B", sdk_script, "verify", app_copy, "installed", "--profile", profile, env=clean)
        run("python3", "-B", sdk_script, "verify", app_copy / "data/hdr210-vulkan", "native", "--profile", profile, env=clean)
    except Exception:
        shutil.rmtree(tmp_app, ignore_errors=True)
        raise
    atomic_swap_dir(app_copy, out_dir / "app")
    shutil.rmtree(tmp_app, ignore_errors=True)
    print(f"Built and verified YU Player ({profile.upper()}) at {out_dir / 'app/fly_narwhal'}")


def publish_artifacts(root, out_dir, app_dir, profile, lock_path, lock, targets, hdr210_src=None, allow_dirty=False):
    if profile != "full":
        raise RuntimeError("--publish is only permitted on the 'full' profile (never publish stripped QA builds)")
    app_dir = app_dir.resolve(strict=True)
    repos = [root / info["path"] for info in lock["source"].values()] + [HERE.parent, app_dir]
    if hdr210_src:
        repos.append(hdr210_src.resolve(strict=True))
    if not allow_dirty:
        for repo in repos:
            dirty = subprocess.check_output(
                ["git", "-C", str(repo), "status", "--porcelain", "-uno"], text=True
            ).strip()
            if dirty:
                raise RuntimeError(f"Publish gate rejected dirty git repository: {repo}\n{dirty}")

    contract_script = (app_dir / "scripts/linux/cb1_contract.py").resolve(strict=True)
    run("python3", "-B", contract_script, "check", "--profile", profile, "--build-lock", lock_path)

    dist_dir = out_dir / "dist"
    dist_dir.mkdir(parents=True, exist_ok=True)
    clean = clean_loader_env()
    published = []

    if "app" in targets:
        app_bundle = (out_dir / "app").resolve(strict=True)
        emb_sdk = (out_dir / "stage/embedded").resolve(strict=True)
        portable_script = (app_dir / "scripts/release/manual_portable.py").resolve(strict=True)
        out = subprocess.check_output(
            [
                "python3", "-B", str(portable_script), "create",
                "--platform", "linux-x64",
                "--profile", f"linux-dv-{profile}",
                "--bundle", str(app_bundle),
                "--sdk", str(emb_sdk),
                "--output", str(dist_dir),
            ],
            env=clean,
            text=True,
        ).strip()
        archive_path = Path(out.splitlines()[-1])
        with tempfile.TemporaryDirectory(prefix=".yu-unpack-", dir=dist_dir) as td:
            run("python3", "-B", portable_script, "extract", archive_path, td, env=clean)
        published.append(archive_path)

    if "standalone" in targets:
        standalone_stage = (out_dir / "stage/standalone").resolve(strict=True)
        standalone_script = (HERE / "linux_cb1_standalone.py").resolve(strict=True)
        out = subprocess.check_output(
            [
                "python3", "-B", str(standalone_script), "pack",
                str(standalone_stage),
                "--dist-dir", str(dist_dir),
                "--profile", profile,
            ],
            env=clean,
            text=True,
        ).strip()
        published.append(Path(out.splitlines()[-1].split(": ", 1)[-1]))

    print("PUBLISH GATE PASS:")
    for item in published:
        print(f"  - {item}")
        print(f"  - {item}.sha256")


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--root", type=Path, required=True, help="approved workspace root containing src/* and deps/*")
    p.add_argument("--out-dir", type=Path, help="output root (default: <root>/out/linux-x64/<profile>)")
    p.add_argument(
        "--stage",
        choices=("deps", "libplacebo", "core", "hdr210", "mpv", "embedded", "preflight",
                 "stage", "standalone", "app", "publish", "all"),
        required=True,
        help="build stage or 'all' for full sequential Linux pipeline",
    )
    p.add_argument("--jobs", type=int, default=2, help="global compilation concurrency budget (default: 2)")
    p.add_argument("--profile", choices=("qa", "full"), default="qa")
    p.add_argument("--vulkan-sdk", type=Path)
    p.add_argument("--compiler-sdk", type=Path, help="optional SDK with usr/include and usr/lib/x86_64-linux-gnu")
    p.add_argument("--hdr210-src", type=Path, help="caller-supplied external authorized HDR210 CMake source tree")
    p.add_argument("--hdr210-sdk", type=Path, help="authorized separate SDK rebuilt against this CB1 libplacebo")
    p.add_argument("--dxc", type=Path, help="SPIR-V-enabled dxc executable for external HDR210 build")
    p.add_argument("--spirv-val", type=Path, help="spirv-val executable for external HDR210 build")
    p.add_argument("--spirv-dis", type=Path, help="spirv-dis executable for external HDR210 build")
    p.add_argument("--stock-ffmpeg-include", type=Path, help="same-version stock FFmpeg headers for CB1 ABI rejection test")
    p.add_argument("--rpath-link", type=Path)
    p.add_argument("--app-dir", type=Path, help="application repo path for stage/app/publish (default: <root>/src/yuplayer)")
    p.add_argument("--patchelf", type=Path, help="patchelf binary path for SDK/standalone staging")
    p.add_argument("--pub-cache", type=Path, help="offline Dart/Flutter pub-cache directory")
    p.add_argument("--skip-app", action="store_true", help="when --stage all, stop after SDK/standalone staging")
    p.add_argument("--publish", action="store_true", help="when --stage all --profile full, also run publish gate")
    p.add_argument("--publish-targets", default="app,standalone",
                   help="comma-separated publish targets: app,standalone (default: both)")
    p.add_argument("--allow-dirty", action="store_true",
                   help="bypass git clean check during publish dry-run (never for formal releases)")
    p.add_argument("--run-core-tests", action="store_true", help="run complete CB1 test suite")
    a = p.parse_args()
    if a.jobs < 1:
        p.error("jobs must be positive")

    root = a.root.resolve(strict=True)
    lock_path, lock, ff_options = load_profile_lock(a.profile)
    integration = lock["integration"]
    src = check_source(root, lock)

    out_dir = a.out_dir.resolve() if a.out_dir else (root / "out/linux-x64" / a.profile)
    build = out_dir / "build"
    prefix = out_dir / "prefix"
    for path in (out_dir, build, prefix, out_dir / "tmp"):
        path.mkdir(parents=True, exist_ok=True)

    ff = prefix / "ffmpeg"
    lp = prefix / "libplacebo"
    core = prefix / "cb1"
    hdr = a.hdr210_sdk.resolve() if a.hdr210_sdk else (prefix / "hdr210")
    mpv_native = prefix / "mpv-native"
    mpv_embedded = prefix / "mpv-embedded"

    tc = root / "deps/toolchains"
    vulkan_sdk = a.vulkan_sdk or first_existing(tc / "vulkan/sdkroot")
    compiler_sdk = a.compiler_sdk or first_existing(tc / "vulkan/sdk")
    stock_ff_inc = a.stock_ffmpeg_include or first_existing(
        root / "deps/stock-abi-headers/ffmpeg/include",
        root / "deps/ffmpeg/include",
    )
    rpath_link = a.rpath_link or first_existing(tc / "mpv/sysroot/usr/lib/x86_64-linux-gnu")
    dxc = a.dxc or first_existing(tc / "vulkan/dxc/bin/dxc")
    spirv_val = a.spirv_val or first_existing(tc / "vulkan/sdk/usr/bin/spirv-val")
    spirv_dis = a.spirv_dis or first_existing(tc / "vulkan/sdk/usr/bin/spirv-dis")
    app_dir = a.app_dir or (root / "src/yuplayer")
    patchelf = a.patchelf or first_existing(
        tc / "host-tools/bin/patchelf",
        shutil.which("patchelf"),
    )
    pub_cache = a.pub_cache or first_existing(root / "deps/pub-cache")

    vk_headers = src["libplacebo"] / "3rdparty/Vulkan-Headers/include"
    env = configure_engine_env(root, out_dir, ff, lp, core, hdr if hdr.exists() else None, rpath_link)

    publish_targets = [t.strip() for t in a.publish_targets.split(",") if t.strip()]
    if not set(publish_targets) <= {"app", "standalone"} or not publish_targets:
        p.error("--publish-targets must be a subset of app,standalone")

    if a.stage == "all":
        stages = ["deps", "core", *(["hdr210"] if a.hdr210_src else []), "mpv", "embedded", "preflight", "stage"]
        if a.profile == "full":
            stages.append("standalone")
        if not a.skip_app:
            stages.append("app")
        if a.publish:
            stages.append("publish")
    else:
        stages = [a.stage]

    for st in stages:
        if st == "deps":
            build_ffmpeg(src["ffmpeg"], build / "ffmpeg", ff, vk_headers, ff_options, a.jobs, env,
                         sysroot=first_existing(tc / "mpv/sysroot"))
            build_libplacebo(src["libplacebo"], build / "libplacebo", lp, vk_headers, vulkan_sdk, compiler_sdk, a.jobs, env)
            print(f"CB1 {a.profile.upper()} FFmpeg and libplacebo built.")
        elif st == "libplacebo":
            build_libplacebo(src["libplacebo"], build / "libplacebo", lp, vk_headers, vulkan_sdk, compiler_sdk, a.jobs, env)
            print(f"CB1 {a.profile.upper()} libplacebo rebuilt.")
        elif st == "core":
            if not stock_ff_inc:
                p.error("--stock-ffmpeg-include required")
            build_cb1_core(src["cb1"], build / "cb1", core, ff, lp, stock_ff_inc, a.jobs, a.run_core_tests, env)
            print(f"Core SDK installed ({a.profile.upper()}).")
        elif st == "hdr210":
            if not a.hdr210_src:
                p.error("--hdr210-src required for --stage hdr210")
            if not (dxc and spirv_val and spirv_dis):
                p.error("--dxc, --spirv-val, and --spirv-dis required for --stage hdr210")
            build_hdr210(a.hdr210_src, build / "hdr210", hdr, lp, vk_headers, dxc, spirv_val, spirv_dis, a.jobs, env)
            prepend_env_paths(env, "LD_LIBRARY_PATH", [hdr / "lib"])
            print(f"External HDR210 SDK installed at {hdr}")
        elif st in ("mpv", "embedded", "preflight"):
            if not hdr.exists():
                p.error(f"HDR210 SDK not found at {hdr}; pass --hdr210-sdk or build --stage hdr210 first")
            prepend_env_paths(env, "LD_LIBRARY_PATH", [hdr / "lib"])
            check = [
                "python3", "-B", HERE / "check-cb1-linux.py",
                "--ffmpeg-lib", ff / "lib",
                "--placebo-lib", lp / "lib",
                "--hdr210-lib", hdr / "lib",
                "--ffmpeg", ff / "bin/ffmpeg",
            ]
            run(*check, "--deps-only", env=env)
            if st == "mpv":
                build_mpv_variant(src["mpv"], build / "mpv-native", mpv_native, hdr, rpath_link,
                                  False, a.jobs, env, integration, ff_bin=ff / "bin")
            elif st == "embedded":
                build_mpv_variant(src["mpv"], build / "mpv-embedded", mpv_embedded, hdr, rpath_link,
                                  True, a.jobs, env, integration, ff_bin=ff / "bin")
            if st in ("mpv", "preflight"):
                run(*check, "--mpv", build / "mpv-native/mpv", "--libmpv", build / "mpv-native/libmpv.so.2.7.0", env=env)
            if st == "preflight" and (build / "mpv-embedded/libmpv.so.2.7.0").exists():
                run(*check, "--mpv", build / "mpv-native/mpv", "--libmpv", build / "mpv-embedded/libmpv.so.2.7.0", env=env)
        elif st == "stage":
            if not patchelf:
                p.error("--patchelf required for --stage stage")
            prepend_env_paths(env, "LD_LIBRARY_PATH", [hdr / "lib"])
            stage_sdk(root, out_dir, app_dir, patchelf, a.profile, env)
        elif st == "standalone":
            if not patchelf:
                p.error("--patchelf required for --stage standalone")
            prepend_env_paths(env, "LD_LIBRARY_PATH", [hdr / "lib"])
            stage_standalone(root, out_dir, patchelf, a.profile, env)
        elif st == "app":
            build_app(root, out_dir, src["mpv"], app_dir, pub_cache, a.profile, lock_path, a.jobs)
        elif st == "publish":
            publish_artifacts(root, out_dir, app_dir, a.profile, lock_path, lock,
                              publish_targets, hdr210_src=a.hdr210_src, allow_dirty=a.allow_dirty)


if __name__ == "__main__":
    main()
