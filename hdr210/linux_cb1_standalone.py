#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Stage, verify, smoke-test, and publish the Linux portable standalone mpv (br_dev_dv CB1/HDR210)."""
import argparse
import ctypes as ct
import hashlib
import json
import os
from pathlib import Path, PurePosixPath
import re
import shutil
import socket
import subprocess
import sys
import tarfile
import tempfile
import time

sys.dont_write_bytecode = True

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
from standalone_profile import profile_signature, render_config  # noqa: E402
import build_provenance as provenance

PROFILE_NAME = "linux-vulkan"
EXTRA = (
    "libdisplay-info.so.1", "libXpresent.so.1",
    "libwayland-client.so.0", "libwayland-cursor.so.0", "libwayland-egl.so.1",
)
ASSETS = {
    "scripts/hdr210.lua": "hdr210.lua",
    "hdr210/menu.json": "menu.json",
    "hdr210/remote/hdr210_profiles.lua": "hdr210_profiles.lua",
    "hdr210/remote/hdr210_remote.lua": "hdr210_remote.lua",
}
BINDINGS = (
    "Ctrl+Alt+h script-message-to hdr210 menu main\n"
    "Ctrl+Alt+d script-message-to hdr210 demo\n"
).encode("utf-8")
LAUNCHER = (
    b'#!/bin/sh\nset -eu\n'
    b'here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd -P)\n'
    b'config="$here/portable_config"\n'
    b'if [ ! -d "$config/script-opts" ]; then\n'
    b'    (umask 077; mkdir -p -- "$config/script-opts") 2>/dev/null ||\n'
    b'        printf "%s\\n" "HDR210: configuration directory is read-only; profile changes cannot be saved." >&2\n'
    b'fi\n'
    b'exec "$here/bin/mpv" --config-dir="$config" "$@"\n'
)
README_TEMPLATE = """mpv + HDR210 + Dolby Vision (CB1/Native) — Ubuntu 24.04 x86-64 独立便携版 ({codec_profile})
解压整个目录到任意新位置，运行 ./run-mpv.sh /path/to/movie.mkv。
快捷键：Ctrl+Alt+H 打开 madVR HDR210 中文/英文菜单；Ctrl+Alt+D 切换分屏对比。
内嵌独立匹配的 FFmpeg 9.1 (dovi_split)、libplacebo 7.420、CB1 2.4 与 MADVR HDR210 运行库，不依赖系统 FFmpeg。
使用系统已安装的 CJK 字体、Vulkan/VAAPI 驱动及桌面音频运行库。
只有显示链路支持时才启用对应 HDR210/PQ 能力；CB1 Reference 默认关闭，按需显式启用。
播放器会自动查找本地外挂字幕/音轨，同类邻近文件可进入播放列表，退出自动记录续播位置。
本包不含任何个人配置、播放历史、凭据或日志；个人设置仅保留在解压目录 portable_config/ 内，请勿随包转发。
请勿与其他版本的动态库混用。
"""
FULL_REQUIRED_DECODERS = (
    "hevc", "h264", "av1", "vp9", "mpeg2video", "vc1",
    "aac", "ac3", "eac3", "truehd", "dca", "flac", "opus", "vorbis", "mp3",
    "pgssub", "ass", "subrip", "webvtt", "dvdsub", "dvbsub",
)
FULL_REQUIRED_DEMUXERS = ("matroska", "mpegts", "mov", "avi", "flac", "ogg", "hls", "dash")
FORBIDDEN_PRIVACY = re.compile(
    r"(^|[_. -])(tokens?|secrets?|passwords?|credentials?|signing|keystore|private[-_]key|"
    r"dumps?|logs?|watch_later)([_. -]|$)",
    re.IGNORECASE,
)
FORBIDDEN_SUFFIXES = (
    ".mkv", ".m2ts", ".mp4", ".mov", ".avi", ".webm", ".wav", ".log",
    ".pdb", ".dmp", ".pem", ".pfx", ".p12", ".key", ".jks", ".zip", ".tar", ".gz",
)


def require(ok, message):
    if not ok:
        raise RuntimeError(message)


def sha(path: Path) -> str:
    with path.open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def run_out(*args, env=None) -> str:
    return subprocess.check_output([str(a) for a in args], env=env, text=True).strip()


def clean_env():
    env = dict(os.environ)
    for key in ("LD_LIBRARY_PATH", "LD_PRELOAD", "LIBMPV_LIBRARY_PATH"):
        env.pop(key, None)
    env["LC_ALL"] = "C"
    return env


def load_lock(profile: str):
    lock_file = HERE / ("cb1-full.lock.json" if profile == "full" else "cb1-development.lock.json")
    raw = lock_file.read_bytes()
    return json.loads(raw), hashlib.sha256(raw).hexdigest()


def load_task_contract(path: Path | None):
    if path is None:
        env_path = os.environ.get("YU_TASK_CONTRACT")
        if not env_path:
            return None
        path = Path(env_path)
    data = json.loads(Path(path).resolve(strict=True).read_text(encoding="utf-8"))
    require(
        data.get("schema") == 1 and bool(data.get("dev_task")) and data.get("publishable") is False,
        f"Invalid dev task contract: {path}",
    )
    return data


def reject_private_path(rel_posix: str):
    parts = rel_posix.split("/")
    require(
        all(p and p not in {".", ".."} and not p.startswith(".") for p in parts),
        f"Unsafe path in standalone bundle: {rel_posix}",
    )
    require(
        not any(FORBIDDEN_PRIVACY.search(p) for p in parts)
        and not rel_posix.casefold().endswith(FORBIDDEN_SUFFIXES),
        f"Prohibited privacy/media file in standalone bundle: {rel_posix}",
    )


def stage(root: Path, out_dir: Path, dest: Path, patchelf: Path, profile: str, task_contract: Path | None = None):
    root = root.resolve(strict=True)
    out_dir = out_dir.resolve(strict=True)
    dest = dest.resolve()
    lock, lock_sha = load_lock(profile)
    task_data = load_task_contract(task_contract)
    if task_data:
        require(task_data["profile"] == profile,
                f"Task contract profile mismatch: {task_data['profile']} != {profile}")
    integ = lock["integration"]
    rt = lock["runtime"]

    if task_data:
        sources = {k: Path(v).resolve(strict=True) for k, v in task_data["sources"].items()}
        mpv_src = sources["mpv"]
        ff_src = sources["ffmpeg"]
        lp_src = sources["libplacebo"]
        cb1_src = sources["cb1"]
        prefixes = {k: Path(v).resolve(strict=True) for k, v in task_data["prefixes"].items()}
        ff_prefix = prefixes["ffmpeg"]
        lp_lib = prefixes["libplacebo"] / "lib"
        hdr_prefix = prefixes["hdr210"]
        native_prefix = prefixes["mpv-native"]
        asset_hashes = task_data.get("asset_sha256") or integ["asset_sha256"]
    else:
        mpv_src = root / lock["source"]["mpv"]["path"]
        ff_src = root / lock["source"]["ffmpeg"]["path"]
        lp_src = root / lock["source"]["libplacebo"]["path"]
        cb1_src = root / lock["source"]["cb1"]["path"]
        prefix = out_dir / "prefix"
        ff_prefix = prefix / "ffmpeg"
        lp_lib = prefix / "libplacebo/lib"
        hdr_prefix = prefix / "hdr210"
        native_prefix = prefix / "mpv-native"
        asset_hashes = integ["asset_sha256"]

    placebo = rt["libplacebo_soname"]
    av_libs = tuple(rt["ffmpeg_sonames"])
    known = {
        "libmadvr.so": hdr_prefix / "lib/libmadvr.so",
        placebo: lp_lib / placebo,
        **{n: ff_prefix / "lib" / n for n in av_libs},
    }
    if (native_prefix / "lib" / placebo).exists():
        require(sha(native_prefix / "lib" / placebo) == sha(lp_lib / placebo), "mismatched native LP")
    if (native_prefix / "lib/libmadvr.so").exists():
        require(sha(native_prefix / "lib/libmadvr.so") == sha(hdr_prefix / "lib/libmadvr.so"), "mismatched native MADVR")

    resolved = {}
    for line in run_out("ldd", native_prefix / "bin/mpv").splitlines():
        fields = line.split()
        if len(fields) >= 3 and fields[1] == "=>":
            resolved[fields[0]] = Path(fields[2]).resolve()
            if fields[0] in {*EXTRA, "libluajit-5.1.so.2"}:
                known[fields[0]] = Path(fields[2])
    for name in ("libmadvr.so", placebo, *av_libs):
        allowed = {known[name].resolve()}
        if name in ("libmadvr.so", placebo) and (native_prefix / "lib" / name).exists():
            allowed.add((native_prefix / "lib" / name).resolve())
        require(resolved.get(name) in allowed, f"mismatched provider {name}: {resolved.get(name)}")

    (dest / "bin").mkdir(parents=True, exist_ok=False)
    (dest / "lib").mkdir(parents=True, exist_ok=False)
    (dest / "licenses").mkdir(parents=True, exist_ok=False)

    lib_names = sorted({*known.keys()})
    for name in lib_names:
        target = dest / "lib" / name
        shutil.copy2(known[name], target)
        subprocess.run([str(patchelf), "--force-rpath", "--set-rpath", "$ORIGIN", str(target)], check=True)

    for exe, src in (("mpv", native_prefix / "bin/mpv"), ("ffprobe", ff_prefix / "bin/ffprobe")):
        target = dest / "bin" / exe
        shutil.copy2(src, target)
        subprocess.run([str(patchelf), "--force-rpath", "--set-rpath", "$ORIGIN/../lib", str(target)], check=True)
        target.chmod(0o755)

    menu_dir = mpv_src / "player/hdr210_remote"
    for rel, src_name in ASSETS.items():
        asset_path = menu_dir / src_name
        require(sha(asset_path) == asset_hashes[src_name], f"unexpected asset hash: {src_name}")
        for owner in ("portable_config", "etc/mpv"):
            dst = dest / owner / rel
            dst.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(asset_path, dst)

    (dest / "portable_config/mpv.conf").write_text(render_config(PROFILE_NAME), encoding="utf-8")
    (dest / "portable_config/input.conf").write_bytes(BINDINGS)
    (dest / "run-mpv.sh").write_bytes(LAUNCHER)
    (dest / "run-mpv.sh").chmod(0o755)
    (dest / "README-LINUX.txt").write_text(
        README_TEMPLATE.format(codec_profile=integ["codec_profile"]), encoding="utf-8"
    )

    if (native_prefix / "share").is_dir():
        for src in sorted((native_prefix / "share").rglob("*")):
            if src.is_file() and not src.is_symlink():
                rel = src.relative_to(native_prefix)
                dst = dest / rel
                dst.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(src, dst)

    hdr_license = hdr_prefix / "share/doc/libmadvr/LICENSE.LGPL"
    require(hdr_license.is_file(), f"missing installed HDR210 license: {hdr_license}")
    license_map = [
        ("mpv-LICENSE.GPL", mpv_src / "LICENSE.GPL"),
        ("mpv-LICENSE.LGPL", mpv_src / "LICENSE.LGPL"),
        ("ffmpeg-COPYING.LGPLv2.1", ff_src / "COPYING.LGPLv2.1"),
        ("ffmpeg-COPYING.GPLv2", ff_src / "COPYING.GPLv2"),
        ("libplacebo-LICENSE", lp_src / "LICENSE"),
        ("CB1-LICENSE", cb1_src / "LICENSE"),
        ("civetweb-LICENSE.md", mpv_src / "subprojects/cinema-civetweb/LICENSE.md"),
        ("libmadvr-LICENSE.LGPL", hdr_license),
    ]
    if profile == "full":
        license_map.append(("ffmpeg-COPYING.GPLv3", ff_src / "COPYING.GPLv3"))
    for name, src in license_map:
        shutil.copy2(src, dest / "licenses" / name)

    files = {}
    for p in sorted(dest.rglob("*")):
        if p.is_file():
            rel = p.relative_to(dest).as_posix()
            reject_private_path(rel)
            files[rel] = sha(p)

    engine_meta = {
        "mpv-src": task_data["pins"]["mpv-src"] if task_data else lock["source"]["mpv"]["revision"],
        "ffmpeg": task_data["pins"]["ffmpeg"] if task_data else lock["source"]["ffmpeg"]["revision"],
        "libplacebo-src": task_data["pins"]["libplacebo-src"] if task_data else lock["source"]["libplacebo"]["revision"],
        "libplacebo": integ["libplacebo_version"],
        "cb1": task_data["pins"]["cb1"] if task_data else lock["source"]["cb1"]["revision"],
        "profile": integ["profile"],
        "codec_profile": integ["codec_profile"],
    }
    manifest = {
        "schema": 1,
        "product": "standalone-portable",
        "platform": "linux-x86_64",
        "backend": "vulkan",
        "codec_profile": integ["codec_profile"],
        "profile": integ["profile"],
        "public_lock_sha256": lock_sha,
        "standalone_profile": profile_signature(PROFILE_NAME),
        "engine": engine_meta,
        "files": files,
    }
    if task_data:
        manifest["dev_task"] = task_data["dev_task"]
        manifest["publishable"] = False
        manifest["task_contract_sha256"] = task_data["pins"]["contract_sha256"]
    (dest / "manifest.json").write_text(json.dumps(manifest, indent=2, sort_keys=True) + "\n", encoding="utf-8")
    verify(dest, profile, task_contract=task_contract)


def verify(root: Path, profile: str, *, check_abi=True, task_contract: Path | None = None):
    root = root.resolve(strict=True)
    lock, lock_sha = load_lock(profile)
    task_data = load_task_contract(task_contract)
    if task_data:
        require(task_data["profile"] == profile,
                f"Task contract profile mismatch: {task_data['profile']} != {profile}")
    integ = lock["integration"]
    rt = lock["runtime"]
    placebo = rt["libplacebo_soname"]
    av_libs = tuple(rt["ffmpeg_sonames"])
    asset_hashes = (task_data.get("asset_sha256") or integ["asset_sha256"]) if task_data else integ["asset_sha256"]

    meta = json.loads((root / "manifest.json").read_text(encoding="utf-8"))
    require(
        meta.get("product") == "standalone-portable"
        and meta.get("platform") == "linux-x86_64"
        and meta.get("backend") == "vulkan"
        and meta.get("codec_profile") == integ["codec_profile"]
        and meta.get("profile") == integ["profile"]
        and meta.get("public_lock_sha256") == lock_sha
        and meta.get("standalone_profile") == profile_signature(PROFILE_NAME),
        "Standalone portable manifest identity mismatch",
    )
    if task_data:
        require(
            meta.get("dev_task") == task_data["dev_task"]
            and meta.get("publishable") is False
            and meta.get("task_contract_sha256") == task_data["pins"]["contract_sha256"],
            "Standalone dev task manifest identity mismatch",
        )
    else:
        require(
            "dev_task" not in meta and meta.get("publishable", True) is True,
            "Dev task standalone bundle cannot pass baseline verification",
        )
    files = meta.get("files")
    require(isinstance(files, dict) and files, "Missing standalone file inventory")

    actual_files = set()
    for p in root.rglob("*"):
        rel = p.relative_to(root).as_posix()
        require(not p.is_symlink(), f"Symlink not allowed in standalone bundle: {rel}")
        if p.is_file() and rel != "manifest.json":
            reject_private_path(rel)
            actual_files.add(rel)
    require(actual_files == set(files.keys()), "Standalone file inventory drift detected")

    required_licenses = {
        "licenses/mpv-LICENSE.GPL", "licenses/mpv-LICENSE.LGPL",
        "licenses/ffmpeg-COPYING.LGPLv2.1", "licenses/ffmpeg-COPYING.GPLv2",
        "licenses/libplacebo-LICENSE", "licenses/CB1-LICENSE",
        "licenses/civetweb-LICENSE.md", "licenses/libmadvr-LICENSE.LGPL",
    }
    if profile == "full":
        required_licenses.add("licenses/ffmpeg-COPYING.GPLv3")
    required_core = {
        "bin/mpv", "bin/ffprobe", "run-mpv.sh", "README-LINUX.txt",
        "portable_config/mpv.conf", "portable_config/input.conf",
        *(f"portable_config/{k}" for k in ASSETS),
        *(f"etc/mpv/{k}" for k in ASSETS),
        *(f"lib/{n}" for n in (*av_libs, placebo, "libmadvr.so", "libluajit-5.1.so.2", *EXTRA)),
        *required_licenses,
    }
    require(required_core <= set(files.keys()),
            f"Missing standalone files: {sorted(required_core - set(files.keys()))}")

    for entry, digest in files.items():
        path = root / entry
        require(re.fullmatch(r"[a-f0-9]{64}", digest) and path.resolve() == path and sha(path) == digest,
                f"Standalone file hash mismatch: {entry}")
    for rel, src_name in ASSETS.items():
        expected = asset_hashes[src_name]
        require(files[f"portable_config/{rel}"] == expected and files[f"etc/mpv/{rel}"] == expected,
                f"Standalone asset hash mismatch: {rel}")
    require((root / "run-mpv.sh").read_bytes() == LAUNCHER and os.access(root / "run-mpv.sh", os.X_OK),
            "Invalid standalone run-mpv.sh launcher")
    require((root / "portable_config/mpv.conf").read_bytes() == render_config(PROFILE_NAME).encode("utf-8"),
            "Invalid standalone portable mpv.conf")
    require((root / "portable_config/input.conf").read_bytes() == BINDINGS,
            "Invalid standalone portable input.conf")

    if not check_abi:
        return meta

    cenv = clean_env()
    for exe in ("mpv", "ffprobe"):
        out = subprocess.check_output(["ldd", "-r", str(root / "bin" / exe)],
                                      env=cenv, text=True, stderr=subprocess.STDOUT)
        require("not found" not in out and "undefined symbol" not in out, out)
        needed = av_libs if exe == "ffprobe" else (*av_libs, placebo, "libmadvr.so", "libluajit-5.1.so.2", *EXTRA)
        for lib in needed:
            m = re.search(rf"^\s*{re.escape(lib)} => (.+?) \(", out, re.M)
            require(m and Path(m[1]).resolve() == root / "lib" / lib,
                    f"Standalone {exe} resolved {lib} to unexpected provider")

    def check_marker(lib, sym, expected, wide=False):
        fn = getattr(ct.CDLL(str(root / "lib" / lib)), sym)
        fn.restype = ct.c_uint64 if wide else ct.c_uint
        require(fn() == expected, f"Standalone ABI mismatch {sym}")

    for sym, hexval in rt["libplacebo_cb1_abis"].items():
        check_marker(placebo, sym, int(hexval, 16))
    ff_abi = int(rt["ffmpeg_metadata_abi"], 16)
    check_marker("libavutil.so.61", "av_dovi_cb1_metadata_abi", ff_abi, True)
    check_marker("libavcodec.so.63", "avcodec_dovi_cb1_metadata_abi", ff_abi, True)
    check_marker("libmadvr.so", "hdr210_gpu_cb1_libplacebo_abi", int(rt["hdr210_cb1_libplacebo_abi"], 16), True)

    mpv_sha = (task_data["pins"]["mpv-src"] if task_data else lock["source"]["mpv"]["revision"]).split("-", 1)[0]
    ff_sha = (task_data["pins"]["ffmpeg"] if task_data else lock["source"]["ffmpeg"]["revision"]).split("-", 1)[0]
    mpv_ver = run_out(root / "bin/mpv", "--version", env=cenv)
    ff_ver = run_out(root / "bin/ffprobe", "-version", env=cenv)
    require("g" + mpv_sha[:9] in mpv_ver, "Wrong standalone mpv version")
    require(ff_sha[:8] in mpv_ver and ff_sha[:8] in ff_ver,
            "Wrong standalone FFmpeg version")
    buildconf = run_out(root / "bin/ffprobe", "-buildconf", env=cenv)
    if profile == "full":
        require("--disable-everything" not in buildconf and "--enable-bsf=dovi_split" in buildconf,
                "Standalone full buildconf mismatch")
        decoders = run_out(root / "bin/ffprobe", "-hide_banner", "-decoders", env=cenv)
        demuxers = run_out(root / "bin/ffprobe", "-hide_banner", "-demuxers", env=cenv)
        for c in FULL_REQUIRED_DECODERS:
            require(re.search(rf"^\s*[VASD.][A-Z.]{{5}}\s+{re.escape(c)}\b", decoders, re.M),
                    f"Standalone full missing decoder: {c}")
        for d in FULL_REQUIRED_DEMUXERS:
            require(re.search(rf"^\s*D\s+\S*\b{re.escape(d)}\b", demuxers, re.M),
                    f"Standalone full missing demuxer: {d}")
    else:
        require("--disable-everything" in buildconf and "--enable-bsf=dovi_split" in buildconf,
                "Standalone QA buildconf mismatch")
    tag = f"TASK:{task_data['dev_task']}" if task_data else profile.upper()
    print(f"Standalone portable mpv ({tag}) hashes, clean loader, codecs and ABI OK")
    return meta


def smoke(root: Path, profile: str, scratch_parent: Path, task_contract: Path | None = None):
    root = root.resolve(strict=True)
    lock, _ = load_lock(profile)
    task_data = load_task_contract(task_contract)
    mpv_sha = (task_data["pins"]["mpv-src"] if task_data else lock["source"]["mpv"]["revision"]).split("-", 1)[0]
    placebo = lock["runtime"]["libplacebo_soname"]
    scratch_parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="standalone-smoke.", dir=scratch_parent) as td:
        ctx = Path(td)
        # Run smoke on a relocated copy so the staged directory remains pristine
        # (free of runtime-generated script-opts/watch_later state) and relocation is verified.
        live_root = ctx / "standalone"
        shutil.copytree(root, live_root)
        home = ctx / "home"
        home.mkdir()
        for sub in ("data", "conf", "cache", "xdg-runtime"):
            (ctx / sub).mkdir(mode=0o700)
        # Ambient host config must NOT be loaded by run-mpv.sh.
        ambient = ctx / "conf/mpv"
        ambient.mkdir()
        (ambient / "mpv.conf").write_text("vo=yu-ambient-profile-must-not-load\n", encoding="utf-8")

        env = clean_env()
        for k in ("MPV_HOME", "DISPLAY", "WAYLAND_DISPLAY", "XAUTHORITY"):
            env.pop(k, None)
        env.update(
            HOME=str(home),
            XDG_CONFIG_HOME=str(ctx / "conf"),
            XDG_DATA_HOME=str(ctx / "data"),
            XDG_CACHE_HOME=str(ctx / "cache"),
            XDG_RUNTIME_DIR=str(ctx / "xdg-runtime"),
        )
        args = [
            str(live_root / "run-mpv.sh"), "--idle=yes", "--pause=yes", "--vo=null", "--ao=null",
            "--hwdec=no", "--keep-open=yes", "--input-ipc-server=ipc.sock",
            "--no-resume-playback", "--load-auto-profiles=no",
        ]
        with (ctx / "player.log").open("wb") as log:
            proc = subprocess.Popen(args, cwd=ctx, env=env, stdin=subprocess.DEVNULL,
                                    stdout=log, stderr=subprocess.STDOUT)
            try:
                with socket.socket(socket.AF_UNIX) as conn:
                    conn.settimeout(4)
                    deadline = time.monotonic() + 10
                    sockpath = f"/proc/{proc.pid}/cwd/ipc.sock"
                    while True:
                        try:
                            conn.connect(sockpath)
                            break
                        except (FileNotFoundError, ConnectionRefusedError):
                            require(proc.poll() is None and time.monotonic() < deadline,
                                    f"Standalone run-mpv.sh did not open IPC:\n{(ctx / 'player.log').read_text(errors='ignore')}")
                            time.sleep(0.05)
                    reader = conn.makefile("rb")
                    req_id = 0

                    def rpc(*cmd, optional=False):
                        nonlocal req_id
                        req_id += 1
                        conn.sendall(json.dumps({"command": cmd, "request_id": req_id}).encode() + b"\n")
                        while True:
                            line = reader.readline()
                            require(line, "Unexpected standalone IPC closure")
                            ans = json.loads(line)
                            if ans.get("request_id") == req_id:
                                if ans.get("error") != "success":
                                    require(optional, f"Standalone IPC failed: {cmd}: {ans.get('error')}")
                                return ans.get("data")

                    def until(prop_name, pred):
                        exp = time.monotonic() + 12
                        while time.monotonic() < exp:
                            val = rpc("get_property", prop_name, optional=True)
                            if pred(val):
                                return val
                            time.sleep(0.06)
                        raise RuntimeError(f"Standalone property not observed: {prop_name}")

                    until("user-data/hdr210", lambda v: isinstance(v, dict) and v.get("mapping_mode") == "madvr")
                    require(rpc("get_property", "platform") == "linux", "Unexpected mpv platform")
                    require("g" + mpv_sha[:9] in (rpc("get_property", "mpv-version") or ""),
                            "Standalone wrapper launched wrong mpv version")
                    require(Path(rpc("get_property", "options/config-dir")).resolve() == live_root / "portable_config",
                            "Standalone wrapper did not use portable_config")
                    maps = Path(f"/proc/{proc.pid}/maps").read_text().splitlines()
                    for lib in ("libmadvr.so", placebo, "libluajit-5.1.so.2", "libavcodec.so.63", "libavutil.so.61"):
                        want = str(live_root / "lib" / lib)
                        loaded = {
                            line.split(maxsplit=5)[5] for line in maps
                            if len(line.split(maxsplit=5)) == 6 and line.endswith("/" + lib)
                        }
                        require(loaded == {want}, f"Standalone live mpv loaded wrong {lib}: {loaded}")
                    rpc("keypress", "Ctrl+Alt+h")
                    until("user-data/mpv/console/open", lambda v: v is True)
                    rpc("keypress", "ESC")
                    until("user-data/mpv/console/open", lambda v: v is False)
                    rpc("quit", optional=True)
            finally:
                if proc.poll() is None:
                    proc.terminate()
                try:
                    proc.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    proc.kill()
                    proc.wait(timeout=5)
    print(f"Standalone portable mpv ({profile.upper()}) relocated run-mpv.sh IPC/menu/maps smoke PASS")


def verify_publish_receipt(stage_dir, profile, receipt_path, workspace_root, hdr210_src):
    require(profile == "full" and receipt_path and workspace_root and hdr210_src,
            "Standalone publication requires the full baseline build receipt and source paths")
    root = workspace_root.resolve(strict=True)
    require(HERE.parent == (root/"src/mpv-winbuild").resolve() and
            stage_dir.resolve() == (root/"out/linux-x64/full/stage/standalone").resolve() and
            receipt_path.resolve() == (root/"out/linux-x64/full/receipts/standalone.json").resolve() and
            hdr210_src.resolve() == (root/"src/hdr210-gpu").resolve(),
            "Standalone publication must use the canonical baseline and private source")
    lock = json.loads((HERE/"cb1-full.lock.json").read_text())
    repos = {k:root/v["path"] for k,v in lock["source"].items()}
    repos.update({"mpv-winbuild":HERE.parent, "yuplayer":root/"src/yuplayer",
                  "hdr210-gpu":hdr210_src.resolve(strict=True)})
    actual = provenance.collect_sources(repos,lp_submodules=lock["libplacebo_submodules"])
    provenance.require_clean_sources(actual)
    for name, pin in lock["source"].items():
        require(actual[name]["head"] == pin["revision"] and actual[name]["tree"] == pin["tree"],
                f"Standalone source lock mismatch: {name}")
    private = json.loads((root/"src/yuplayer/scripts/linux/cb1-private-sdk.lock.json").read_text())["hdr210"]
    require(actual["hdr210-gpu"]["head"]==private["revision"]
            and actual["hdr210-gpu"]["tree"]==private["tree"],"Standalone private source lock mismatch")
    require((HERE/"cb1-full.lock.json").read_bytes()==
            (root/"src/yuplayer/scripts/linux/cb1-full.lock.json").read_bytes(),"Standalone public lock mismatch")
    data = json.loads(receipt_path.read_text())
    inputs = data.get("inputs", {})
    require("task" in inputs and inputs["task"] is None, "Standalone dev task cannot be published")
    return provenance.verify_receipt(receipt_path, profile=profile, stage="standalone",
        sources=actual, inputs=inputs, artifact_root=stage_dir, require_clean=True)


def pack(stage_dir: Path, dist_dir: Path, profile: str, *, receipt_path=None,
         workspace_root=None, hdr210_src=None) -> Path:
    receipt = verify_publish_receipt(stage_dir, profile, receipt_path, workspace_root, hdr210_src)
    require(not os.environ.get("YU_TASK_CONTRACT"),
            "Refusing to publish standalone archive under YU_TASK_CONTRACT")
    raw_meta = json.loads((stage_dir / "manifest.json").read_text(encoding="utf-8"))
    require("dev_task" not in raw_meta and raw_meta.get("publishable", True) is True,
            "Refusing to publish non-publishable dev task standalone bundle")
    meta = verify(stage_dir, profile, check_abi=True)
    dist_dir.mkdir(parents=True, exist_ok=True)
    mpv_short = meta["engine"]["mpv-src"][:8]
    cb1_short = meta["engine"]["cb1"][:8]
    stem = f"mpv-hdr210-dv-{mpv_short}-cb1{cb1_short}-linux-x64-{profile}"
    filename = stem + ".tar.gz"
    archive = dist_dir / filename
    sidecar = dist_dir / (filename + ".sha256")
    require(not archive.exists() and not sidecar.exists(), f"Archive already exists: {archive}")

    with tempfile.TemporaryDirectory(prefix=".mpv-pack-", dir=dist_dir) as td:
        tmp_archive = Path(td) / filename
        with tarfile.open(tmp_archive, "w:gz", compresslevel=6) as tf:
            def norm(info):
                info.uid = info.gid = 0
                info.uname = info.gname = ""
                info.mode = 0o755 if info.mode & 0o111 else 0o644
                return info

            entries = sorted([*meta["files"].keys(), "manifest.json"])
            for rel in entries:
                tf.add(stage_dir / rel, arcname=f"{stem}/{rel}", recursive=False, filter=norm)
        digest = sha(tmp_archive)
        require(receipt == verify_publish_receipt(stage_dir, profile, receipt_path, workspace_root, hdr210_src),
                "Standalone source or artifact modified during packaging")
        archive.hardlink_to(tmp_archive)
        try:
            with sidecar.open("x", encoding="ascii") as fp:
                fp.write(f"{digest}  {filename}\n")
        except OSError:
            archive.unlink(missing_ok=True)
            raise

    # Verify safe extraction and full inventory in an isolated temp dir.
    with tempfile.TemporaryDirectory(prefix=".mpv-unpack-", dir=dist_dir) as td:
        td_path = Path(td)
        with tarfile.open(archive, "r:gz") as tf:
            members = tf.getmembers()
            for m in members:
                parts = PurePosixPath(m.name).parts
                require(parts and parts[0] == stem and not any(x in {".", ".."} for x in parts)
                        and (m.isfile() or m.isdir()), f"Unsafe standalone tar member: {m.name}")
            tf.extractall(td_path, members=members, filter="data")
        verify(td_path / stem, profile, check_abi=False)
    print(f"Published standalone archive: {archive}")
    return archive


def main():
    p = argparse.ArgumentParser(description=__doc__)
    sub = p.add_subparsers(dest="cmd", required=True)

    s = sub.add_parser("stage")
    s.add_argument("--root", type=Path, required=True)
    s.add_argument("--out-dir", type=Path, required=True)
    s.add_argument("--dest", type=Path, required=True)
    s.add_argument("--patchelf", type=Path, required=True)
    s.add_argument("--profile", choices=("qa", "full"), default="full")
    s.add_argument("--task-contract", type=Path)

    v = sub.add_parser("verify")
    v.add_argument("stage_dir", type=Path)
    v.add_argument("--profile", choices=("qa", "full"), default="full")
    v.add_argument("--no-abi", action="store_true")
    v.add_argument("--task-contract", type=Path)

    sm = sub.add_parser("smoke")
    sm.add_argument("stage_dir", type=Path)
    sm.add_argument("--profile", choices=("qa", "full"), default="full")
    sm.add_argument("--scratch", type=Path, required=True)
    sm.add_argument("--task-contract", type=Path)

    pk = sub.add_parser("pack")
    pk.add_argument("stage_dir", type=Path)
    pk.add_argument("--dist-dir", type=Path, required=True)
    pk.add_argument("--profile", choices=("qa", "full"), default="full")
    pk.add_argument("--build-receipt", type=Path, required=True)
    pk.add_argument("--workspace-root", type=Path, required=True)
    pk.add_argument("--hdr210-src", type=Path, required=True)

    a = p.parse_args()
    if a.cmd == "stage":
        stage(a.root, a.out_dir, a.dest, a.patchelf, a.profile, task_contract=a.task_contract)
    elif a.cmd == "verify":
        verify(a.stage_dir, a.profile, check_abi=not a.no_abi, task_contract=a.task_contract)
    elif a.cmd == "smoke":
        smoke(a.stage_dir, a.profile, a.scratch, task_contract=a.task_contract)
    elif a.cmd == "pack":
        pack(a.stage_dir, a.dist_dir, a.profile, receipt_path=a.build_receipt,
             workspace_root=a.workspace_root, hdr210_src=a.hdr210_src)


if __name__ == "__main__":
    main()
