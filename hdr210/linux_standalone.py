#!/usr/bin/env python3
"""Seal and smoke-test a trusted Linux HDR210 CLI stage or archive."""
import argparse
import json
import os
from pathlib import Path, PurePosixPath
import socket
import subprocess
import tarfile
import tempfile
import time

from dual_artifacts import MASTER, clean_probe_env, output, publish_manifest, require, sha, verified_manifest

PLACEBO = MASTER["linux"]["libplacebo_soname"]
ASSETS = {
    "scripts/hdr210.lua": "hdr210.lua",
    "hdr210/menu.json": "menu.json",
    "hdr210/remote/hdr210_profiles.lua": "hdr210_profiles.lua",
    "hdr210/remote/hdr210_remote.lua": "hdr210_remote.lua",
}
BINDINGS = ("Ctrl+Alt+h script-message-to hdr210 menu main\n"
            "Ctrl+Alt+d script-message-to hdr210 demo\n").encode()
CONFIG = b"vo=gpu-next\ngpu-api=vulkan\nhwdec=auto-safe\n"
LEGACY_LAUNCHER = (b'#!/bin/sh\nset -eu\n'
                   b'here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd -P)\n'
                   b'exec "$here/bin/mpv" --config-dir="$here/portable_config" "$@"\n')
LAUNCHER = (b'#!/bin/sh\nset -eu\n'
            b'here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd -P)\n'
            b'config="$here/portable_config"\n'
            b'if [ ! -d "$config/script-opts" ]; then\n'
            b'    (umask 077; mkdir -p -- "$config/script-opts") 2>/dev/null ||\n'
            b'        printf "%s\\n" "HDR210: configuration directory is read-only; profile changes cannot be saved." >&2\n'
            b'fi\n'
            b'exec "$here/bin/mpv" --config-dir="$config" "$@"\n')
README = """mpv + HDR210 — Ubuntu 24.04 x86-64 portable CLI
解压整个目录到新位置，运行 ./run-mpv.sh /path/to/movie.mkv。
Ctrl+Alt+H 打开 madVR HDR210 中文/英文菜单；Ctrl+Alt+D 切换分屏。
使用系统已安装的 CJK 字体、Vulkan 驱动、FFmpeg 6.1 及桌面音视频运行库。
只有 Vulkan 显示链路支持时才启用对应 HDR210 能力；PQ 输出取决于显示器与合成器。
本包没有用户配置、历史或校准数据；个人设置保留在本机解包目录内，不要随包转发。
不含 Windows ModernZ、D3D11 或应用 libmpv SDK。请勿混用不同包内的库。
""".encode()
CORE = {"libmadvr.so", PLACEBO, "libluajit-5.1.so.2", "libXpresent.so.1", "libdisplay-info.so.1"}
OPTIONAL = {"libwayland-client.so.0", "libwayland-cursor.so.0", "libwayland-egl.so.1"}
LICENSES = {"licenses/" + n for n in ("CivetWeb", "libmadvr-LGPL", "libplacebo", "mpv-GPL", "mpv-LGPL")}
SHARE = {
    "share/applications/mpv.desktop", "share/bash-completion/completions/mpv",
    "share/fish/vendor_completions.d/mpv.fish", "share/metainfo/mpv.metainfo.xml",
    "share/zsh/site-functions/_mpv", "share/doc/mpv/licenses/libmadvr-LICENSE.LGPL",
    *(f"share/doc/mpv/{n}.conf" for n in
      ("encoding-profiles", "input", "mplayer-input", "mpv", "restore-old-bindings", "restore-osc-bindings")),
    *(f"share/icons/hicolor/{size}x{size}/apps/mpv.png" for size in (16, 32, 64, 128)),
    "share/icons/hicolor/scalable/apps/mpv.svg", "share/icons/hicolor/symbolic/apps/mpv-symbolic.svg",
}


def source_assets(mpv):
    revision = MASTER["repositories"]["mpv-src"]
    require(output("git", "-C", mpv, "rev-parse", "HEAD") == revision,
            "Use the pinned mpv source checkout to verify Linux assets")
    return {dst: subprocess.check_output(
        ["git", "-C", str(mpv), "show", f"{revision}:player/hdr210_remote/{name}"])
        for dst, name in ASSETS.items()}


def audit(root, assets, version=2, dep_notices=(), legacy=True):
    """Strict, Linux-specific release inventory. Reject state even if rehashed."""
    left = {f"etc/mpv/{p}" for p in ASSETS}
    right = {f"portable_config/{p}" for p in ASSETS}
    base = {"bin/mpv", "run-mpv.sh", "portable_config/mpv.conf", *left, *right,
            *LICENSES, *("lib/" + n for n in CORE)}
    if version == 2:
        base |= {"README-LINUX.txt", "portable_config/input.conf"}
    optional = {"manifest.json", *SHARE, *("lib/" + n for n in OPTIONAL),
                *(f"licenses/dependencies/{n}" for n in dep_notices)}
    collision = set()
    files = set()
    for path in root.rglob("*"):
        name = path.relative_to(root).as_posix()
        require(not path.is_symlink() and name.casefold() not in collision,
                f"Unsafe or colliding Linux portable entry: {name}")
        collision.add(name.casefold())
        if path.is_dir():
            require(any(f.startswith(name + "/") for f in base | optional),
                    f"Unexpected Linux portable directory: {name}")
        else:
            require(path.is_file() and name in base | optional,
                    f"Unexpected Linux portable file: {name}")
            files.add(name)
    require(base <= files, f"Missing Linux portable files: {sorted(base - files)}")
    for relative, pinned_bytes in assets.items():
        for owner in ("etc/mpv", "portable_config"):
            require((root / owner / relative).read_bytes() == pinned_bytes,
                    f"Linux HDR210 asset differs from locked mpv source: {owner}/{relative}")
    expected_launcher = LEGACY_LAUNCHER if version == 1 and legacy else LAUNCHER
    require((root / "run-mpv.sh").read_bytes() == expected_launcher and
            (root / "portable_config/mpv.conf").read_bytes() == CONFIG,
            "Wrong Linux launcher or runtime defaults")
    require(os.access(root / "run-mpv.sh", os.X_OK) and os.access(root / "bin/mpv", os.X_OK),
            "Linux portable launcher or mpv is not executable")
    if version == 2:
        require((root / "portable_config/input.conf").read_bytes() == BINDINGS
                and (root / "README-LINUX.txt").read_bytes() == README,
                "Wrong Linux shortcuts or portable guide")
    schema = json.loads(assets["hdr210/menu.json"])
    require(schema.get("fields") and schema.get("builtin_profiles"), "HDR210 menu schema incomplete")


def retrofit(root, assets, dep_notices=(), legacy=True):
    """Promote only a verified pre-v2 stage; leave engine bytes unchanged."""
    audit(root, assets, version=1, dep_notices=dep_notices, legacy=legacy)
    (root / "run-mpv.sh").write_bytes(LAUNCHER)
    (root / "portable_config/input.conf").write_bytes(BINDINGS)
    (root / "README-LINUX.txt").write_bytes(README)
    audit(root, assets, dep_notices=dep_notices)


def archive_sha(archive):
    actual = sha(archive)
    sidecar = archive.with_name(archive.name + ".sha256")
    require(sidecar.read_text(encoding="ascii").strip() == f"{actual}  {archive.name}",
            f"Archive SHA-256 sidecar mismatch: {archive.name}")
    return actual


def unpack(archive, parent):
    """Only regular members under the single known archive root."""
    require(not (parent / "standalone").exists(), "Extraction directory already used")
    with tarfile.open(archive, "r:gz") as bundle:
        members = bundle.getmembers()
        require(len(members) <= 256 and sum(m.size for m in members) <= 256 * 1024**2,
                "Unexpected Linux archive size or member count")
        names = set()
        for member in members:
            name = member.name
            parts = PurePosixPath(name).parts
            require(parts and parts[0] == "standalone" and
                    name == "/".join(parts) and not any(p in {".", ".."} or "\\" in p for p in parts)
                    and name.casefold() not in names and (member.isdir() or member.isfile()),
                    f"Unsafe Linux archive member: {name}")
            names.add(name.casefold())
        bundle.extractall(parent, members=members, filter="data")
    return parent / "standalone"


def check_meta(root, version):
    meta = verified_manifest(root)
    require((meta["platform"], meta["backend"], meta["product"], meta["consumer"], meta["private"],
             meta["libplacebo"]) == ("linux-x86_64", "vulkan", "standalone", "generic", True, PLACEBO)
            and {"-Dcplayer=true", "-Dlibmpv=false", "-Dlua=luajit"} <= set(meta["meson"]),
            "Expected the locked private Linux CLI profile")
    require(meta["files"]["lib/" + PLACEBO] == meta["libplacebo_sha256"],
            "Wrong libplacebo bytes in Linux archive")
    if version == 2:
        require(meta.get("linux_portable_contract") == 2, "Wrong Linux portable package contract")
    return meta


def loaded_module(pid, root, name):
    wanted = str(root / "lib" / name)
    mappings = Path(f"/proc/{pid}/maps").read_text().splitlines()
    names = {line.split(maxsplit=5)[5] for line in mappings
             if len(line.split(maxsplit=5)) == 6 and line.endswith("/" + name)}
    require(names == {wanted}, f"Linux live mpv loaded unexpected {name} path")


def smoke(root, parent, clip=None):
    """Exercise the *extracted* wrapper, real Lua console IPC, and optional decode."""
    context = parent / "runtime"
    context.mkdir()
    home = context / "home"
    home.mkdir()
    for v in ("data", "conf", "cache", "xdg-runtime"):
        (context / v).mkdir(mode=0o700)
    # An unrelated per-user config would reject startup if the wrapper loaded it.
    default = context / "conf" / "mpv"
    default.mkdir()
    (default / "mpv.conf").write_text("vo=yu-ambient-profile-must-not-load\n")
    env = clean_probe_env()
    for variable in ("MPV_HOME", "DISPLAY", "WAYLAND_DISPLAY", "XAUTHORITY"):
        env.pop(variable, None)
    env.update(HOME=str(home), XDG_CONFIG_HOME=str(context/"conf"),
               XDG_DATA_HOME=str(context/"data"), XDG_CACHE_HOME=str(context/"cache"),
               XDG_RUNTIME_DIR=str(context/"xdg-runtime"))
    args = [root/"run-mpv.sh", "--idle=yes", "--pause=yes", "--vo=null", "--ao=null",
            "--hwdec=no", "--keep-open=yes", "--input-ipc-server=ipc.sock",
            "--no-resume-playback", "--load-auto-profiles=no"]
    with (context / "player.log").open("wb") as log:
        proc = subprocess.Popen(args, cwd=context, env=env, stdin=subprocess.DEVNULL,
                                stdout=log, stderr=subprocess.STDOUT)
        try:
            with socket.socket(socket.AF_UNIX) as conn:
                conn.settimeout(4)
                deadline = time.monotonic() + 8
                # Linux sockaddr_un is short; use a relative socket path without chdir.
                sockfile = f"/proc/{proc.pid}/cwd/ipc.sock"
                while True:
                    try:
                        conn.connect(sockfile)
                        break
                    except (FileNotFoundError, ConnectionRefusedError):
                        require(proc.poll() is None and time.monotonic() < deadline,
                                "Linux wrapper did not start IPC")
                        time.sleep(.04)
                reader = conn.makefile("rb")
                request = 0

                def rpc(*cmd, optional=False):
                    nonlocal request
                    request += 1
                    conn.sendall(json.dumps({"command":cmd,"request_id":request}).encode() + b"\n")
                    while True:
                        line = reader.readline()
                        require(line, "Unexpected Linux IPC closure")
                        answer = json.loads(line)
                        if answer.get("request_id") == request:
                            if answer["error"] != "success":
                                require(optional, f"Linux IPC command failed: {cmd[0]}: {answer['error']}")
                            return answer.get("data")

                def prop(key):
                    return rpc("get_property", key, optional=True)

                def until(key, check):
                    expiry = time.monotonic() + 12
                    while time.monotonic() < expiry:
                        value = prop(key)
                        if check(value):
                            return value
                        time.sleep(.06)
                    raise RuntimeError(f"Linux runtime state not observed: {key}")

                state = until("user-data/hdr210", lambda v: isinstance(v, dict) and
                              v.get("mapping_mode") == "madvr")
                require(prop("platform") == "linux" and
                        f'g{MASTER["repositories"]["mpv-src"][:7]}' in (prop("mpv-version") or ""),
                        "Linux wrapper did not launch the pinned mpv executable")
                require(Path(prop("options/config-dir")).resolve() == root/"portable_config",
                        "Linux CLI did not use its packaged config")
                for name in ("libmadvr.so", PLACEBO, "libluajit-5.1.so.2"):
                    loaded_module(proc.pid, root, name)
                rpc("keypress", "Ctrl+Alt+h")
                until("user-data/mpv/console/open", lambda v: v is True)
                rpc("keypress", "ESC")
                until("user-data/mpv/console/open", lambda v: v is False)
                # Opening the menu is not proof the freshly extracted config
                # can save a change. Linux profiles need script-opts on first run.
                profile = root/"portable_config/script-opts/hdr210.json"
                revision = state["revision"]
                for mode in ("mpv", "madvr"):
                    rpc("script-message-to", "hdr210", "set", "mapping_mode", mode)
                    saved = until("user-data/hdr210", lambda v: isinstance(v, dict)
                                  and v.get("mapping_mode") == mode and v["revision"] > revision)
                    require(json.loads(profile.read_text(encoding="utf-8"))["mapping_mode"] == mode,
                            "Linux HDR210 setting did not persist in the extracted profile")
                    revision = saved["revision"]
                if clip:
                    rpc("loadfile", str(clip.resolve(strict=True)), "replace")
                    until("video-params", lambda v: isinstance(v, dict) and v.get("w", 0) > 0)
                    rpc("set_property", "pause", False)
                    until("time-pos", lambda v: isinstance(v, (float, int)) and v > .1)
                rpc("quit")
                require(proc.wait(8) == 0, "Linux portable CLI did not quit normally")
            print(json.dumps({"linux_cli": "ok", "lua_menu": "hotkey opened and closed console",
                              "mode":state["mapping_mode"],"profile_round_trip":True,"decoded":bool(clip)}))
        finally:
            if proc.poll() is None:
                proc.terminate()
                try:
                    proc.wait(4)
                except subprocess.TimeoutExpired:
                    proc.kill()
                    proc.wait(4)


def verify_archive(archive, mpv, clip=None, dep_notices=()):
    archive_sha(archive)
    with tempfile.TemporaryDirectory(prefix=".linux-standalone-verify-中文 ", dir=archive.parent) as tmp:
        parent = Path(tmp).resolve()
        root = unpack(archive, parent)
        check_meta(root, version=2)
        audit(root, source_assets(mpv), dep_notices=dep_notices)
        smoke(root, parent, clip)


def pack_archive(root, archive):
    with tarfile.open(archive, "x:gz", format=tarfile.PAX_FORMAT) as tar:
        def release_member(info):
            info.uid = info.gid = 0
            info.uname = info.gname = ""
            return info
        tar.add(root, arcname="standalone", filter=release_member)
    archive.with_name(archive.name + ".sha256").write_text(
        f"{sha(archive)}  {archive.name}\n", encoding="ascii")


def repack(old, new, mpv, clip=None):
    """Refresh package-only assets from a trusted archived, identical ELF profile."""
    source_digest = archive_sha(old)
    with tempfile.TemporaryDirectory(prefix=".linux-standalone-repack-", dir=new.parent) as tmp:
        parent = Path(tmp).resolve()
        root = unpack(old, parent)
        meta = check_meta(root, version=1)
        assets = source_assets(mpv)
        retrofit(root, assets)
        (root/"manifest.json").unlink()
        meta.pop("files")
        meta["linux_portable_contract"] = 2
        meta["repacked_from_sha256"] = source_digest
        meta["packager_revision"] = output("git", "-C", Path(__file__).parent, "rev-parse", "HEAD")
        meta["meson"] = [flag for flag in meta["meson"] if not flag.startswith("-Dhdr210-sdk=")]
        publish_manifest(root, **meta)
        staged = parent / new.name
        pack_archive(root, staged)
        # Validate from the generated tar, not from the stage we just wrote.
        verify_archive(staged, mpv, clip)
        new.hardlink_to(staged)
        try:
            with new.with_name(new.name + ".sha256").open("x", encoding="ascii") as sidecar:
                sidecar.write(f"{sha(new)}  {new.name}\n")
        except OSError:
            new.unlink()
            raise


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("archive", type=Path)
    parser.add_argument("--mpv-source", type=Path, required=True)
    parser.add_argument("--clip", type=Path)
    parser.add_argument("--repack-from", type=Path,
                        help="verified original same-lock CLI archive, not a build directory")
    args = parser.parse_args()
    try:
        if args.repack_from:
            repack(args.repack_from.resolve(strict=True), args.archive.absolute(),
                   args.mpv_source.resolve(strict=True), args.clip)
        else:
            verify_archive(args.archive.resolve(strict=True), args.mpv_source.resolve(strict=True), args.clip)
    except (RuntimeError, OSError, ValueError, subprocess.CalledProcessError, tarfile.TarError) as error:
        parser.exit(1, f"Linux standalone validation failed: {error}\n")


if __name__ == "__main__":
    main()
