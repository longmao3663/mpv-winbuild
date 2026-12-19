"""Contract and native loading check shared by the two private HDR210 builds."""
import argparse
import ctypes as ct
import hashlib
import json
import os
from pathlib import Path
import platform
import re
import shlex
import subprocess
import sys

LOCKFILE = Path(__file__).with_name("engine-master.lock.json")
MASTER = json.loads(LOCKFILE.read_text(encoding="utf-8"))
BASE_API = ("mpv_client_api_version", "mpv_create", "mpv_initialize", "mpv_set_option_string",
            "mpv_get_property_string", "mpv_free", "mpv_terminate_destroy")
RENDER_API = ("mpv_render_context_create", "mpv_render_context_set_update_callback",
              "mpv_render_context_update", "mpv_render_context_render",
              "mpv_render_context_report_swap", "mpv_render_context_free")


def sha(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def require(ok, message):
    if not ok:
        raise RuntimeError(message)


def output(*args, **kwargs):
    return subprocess.check_output(args, text=True, **kwargs).strip()


def inventory(root, exclude=()):
    files = {}
    for path in sorted(root.rglob("*")):
        name = path.relative_to(root).as_posix()
        if path.is_symlink():
            require(path.resolve(strict=True).is_relative_to(root.resolve()),
                    f"Symlink exits package: {name}")
        if path.is_file() and name not in exclude:
            files[name] = sha(path)
    return files


def publish_manifest(root, **meta):
    file = root / "manifest.json"
    require(not file.exists(), f"{file} exists")
    meta["files"] = inventory(root)
    file.write_text(json.dumps(meta, sort_keys=True, indent=2) + "\n", encoding="utf-8")


def verified_manifest(root, lockfile=LOCKFILE):
    master = json.loads(lockfile.read_text(encoding="utf-8"))
    meta = json.loads((root / "manifest.json").read_text(encoding="utf-8"))
    require(meta["files"] == inventory(root, ("manifest.json",)), "SDK file inventory/hash mismatch")
    require(meta["engine"] == master["repositories"], "SDK source pin mismatch")
    require(meta["engine_lock_sha256"] == sha(lockfile), "SDK engine lock mismatch")
    require(meta["client_api"] == master["client_api"], "SDK client API lock mismatch")
    return meta


def win_module_path(name):
    kernel32 = ct.WinDLL("kernel32")
    get_handle = kernel32.GetModuleHandleW
    get_handle.argtypes = [ct.c_wchar_p]
    get_handle.restype = ct.c_void_p
    module = get_handle(name)
    require(module, f"{name} was not loaded transitively")
    get_name = kernel32.GetModuleFileNameW
    get_name.argtypes = [ct.c_void_p, ct.c_wchar_p, ct.c_uint]
    get_name.restype = ct.c_uint
    buff = ct.create_unicode_buffer(32768)
    count = get_name(module, buff, len(buff))
    require(0 < count < len(buff), f"Cannot resolve loaded {name}")
    return Path(buff.value).resolve()


def linux_map_paths():
    for line in Path("/proc/self/maps").read_text(encoding="utf-8").splitlines():
        items = line.split(maxsplit=5)
        if len(items) == 6 and items[5].startswith("/"):
            yield Path(items[5]).resolve()


def windows_sdk_placebo(root, meta, master):
    placebo = meta["libplacebo"]
    dependencies = master["windows"].get("runtime_dependencies")
    if dependencies:
        want = dependencies["libplacebo"]["dll"]
        require(placebo == [want] and meta.get("runtime_dependencies") == dependencies,
                "Windows runtime pin mismatch")
        require(meta.get("backend") == "d3d11" and meta.get("consumer") == "flynarwhal"
                and meta.get("patch_sha256") == master["windows"]["fly_label_patch_sha256"],
                "Windows consumer or app patch pin mismatch")
        require({p.name.lower() for p in (root / "bin").glob("libplacebo-*.dll")} == {want},
                "Unexpected libplacebo ABI in Windows SDK")
        placebo = want
    require(isinstance(placebo, str) and re.fullmatch(r"libplacebo-[0-9]+\.dll", placebo),
            "Invalid Windows libplacebo DLL name")
    return placebo


def probe_sdk(root, lockfile=LOCKFILE):
    meta = verified_manifest(root, lockfile)
    master = json.loads(lockfile.read_text(encoding="utf-8"))
    require(platform.machine().lower() in {"x86_64", "amd64"}, "Expected native x86-64 host")
    windows = platform.system() == "Windows"
    require(meta["platform"] == ("windows-x64" if windows else "linux-x86_64"), "SDK platform mismatch")
    if windows:
        folder = root / "bin"
        placebo = windows_sdk_placebo(root, meta, master)
        dependency_pins = master["windows"].get("runtime_dependencies")
        names = ("libmpv-2.dll", "libmadvr.dll", placebo)
        require(os.name == "nt", "PE SDK requires Windows")
    else:
        require(platform.system() == "Linux", "ELF SDK requires Linux")
        folder = root / "lib"
        names = ("libmpv.so.2", "libmadvr.so", master["linux"]["libplacebo_soname"])
    require(all((folder / name).is_file() for name in names), "Missing required engine library")
    require(not (root / "bin" / ("mpv.exe" if windows else "mpv")).exists(), "CLI inside app SDK")
    for name in ("client.h", "render.h", "render_d3d11.h", "render_gl.h", "stream_cb.h"):
        require((root / "include/mpv" / name).is_file(), f"missing mpv header {name}")
    directory = os.add_dll_directory(str(folder)) if windows else None
    try:
        lib = ct.CDLL(str(folder / names[0]))
        for name in BASE_API + RENDER_API:
            getattr(lib, name)
        # Do not pre-load madVR/libplacebo: verify libmpv fetched the matching closure.
        expected = [(folder / name).resolve() for name in names]
        if windows:
            require([win_module_path(name) for name in names] == expected, "wrong PE DLL origins")
            if dependency_pins:
                for dll, symbol, expected_version in (
                    (placebo, "pl_version", "v" + dependency_pins["libplacebo"]["version"]),
                    ("avutil-61.dll", "av_version_info", "n" + dependency_pins["ffmpeg"]["version"]),
                ):
                    require(win_module_path(dll) == (folder / dll).resolve(), f"wrong PE origin: {dll}")
                    version = getattr(ct.CDLL(str(folder / dll)), symbol)
                    version.restype = ct.c_char_p
                    version.argtypes = []
                    require(version() == expected_version.encode(), f"wrong runtime version: {dll}")
                require(win_module_path("avfilter-12.dll") == (folder / "avfilter-12.dll").resolve(),
                        "wrong PE origin: avfilter-12.dll")
        else:
            paths = set(linux_map_paths())
            require(all(v in paths for v in expected), "wrong ELF .so origins")
        madvr = ct.CDLL(str(folder / names[1]))
        if windows:
            getattr(madvr, "hdr210_gpu_create")
            if meta["backend"] == "vulkan":
                getattr(madvr, "hdr210_gpu_vk_set_pq_output")
        else:
            getattr(madvr, "hdr210_gpu_vk_set_pq_output")
        lib.mpv_client_api_version.restype = ct.c_ulong
        api = lib.mpv_client_api_version()
        require(f"{api >> 16}.{api & 65535}" == meta["client_api"], f"wrong libmpv API: {api}")
        lib.mpv_create.restype = ct.c_void_p
        lib.mpv_initialize.argtypes = [ct.c_void_p]
        lib.mpv_set_option_string.argtypes = [ct.c_void_p, ct.c_char_p, ct.c_char_p]
        lib.mpv_get_property_string.argtypes = [ct.c_void_p, ct.c_char_p]
        lib.mpv_get_property_string.restype = ct.c_void_p
        lib.mpv_free.argtypes = [ct.c_void_p]
        lib.mpv_terminate_destroy.argtypes = [ct.c_void_p]
        ctx = lib.mpv_create()
        require(ctx, "mpv_create failed")
        try:
            opts = {"config": "no", "load-scripts": "no", "vo": "null", "ao": "null",
                    "vf": "madvr-hdr210"}
            if meta["consumer"] == "flynarwhal":
                opts["hdr210-show-labels"] = "no"
            for key, value in opts.items():
                require(lib.mpv_set_option_string(ctx, key.encode(), value.encode()) >= 0, f"mpv option: {key}")
            require(lib.mpv_initialize(ctx) == 0, "mpv_initialize failed")

            def prop(key):
                ptr = lib.mpv_get_property_string(ctx, key.encode())
                require(ptr, f"Missing mpv property: {key}")
                try:
                    return ct.string_at(ptr).decode()
                finally:
                    lib.mpv_free(ptr)

            version = prop("mpv-version")
            # Engine states Git SHA with 7+ hex chars. A verified Windows consumer patch
            # is the only allowed divergence, and has its own hash in the manifest.
            require(re.search(r"g" + master["repositories"]["mpv-src"][:7], version)
                    and ("dirty" not in version or meta["consumer"] == "flynarwhal"),
                    f"Unexpected mpv-version: {version}")
            flags = set(shlex.split(prop("mpv-configuration"), posix=True))
            required = {"-Dlibmpv=true", "-Dcplayer=false",
                        "-Dlua=lua52" if windows else "-Dlua=disabled"}
            require(required <= flags, f"Incorrect app profile flags: expected {required}")
            require("madvr-hdr210" in prop("vf"), "HDR210 filter missing")
            print(json.dumps({"version": version, "api": meta["client_api"], "modules": names,
                              "render_exports": len(RENDER_API), "initialized": True}))
        finally:
            lib.mpv_terminate_destroy(ctx)
    finally:
        if directory is not None:
            directory.close()


def clean_probe_env():
    drop = {"LD_LIBRARY_PATH", "LD_PRELOAD", "LIBMPV_LIBRARY_PATH"}
    env = {k: v for k, v in os.environ.items()
           if k not in drop and not k.startswith(("MPV_HDR210_", "MPV_D3D11_"))}
    if os.name == "nt":
        env["PATH"] = os.pathsep.join((str(Path(sys.executable).parent),
                                      str(Path(os.environ["SystemRoot"]) / "System32"),
                                      os.environ["SystemRoot"]))
    return env


def probe_command(root, lockfile=LOCKFILE):
    return [sys.executable, "-B", Path(__file__), "verify-sdk", root, "--engine-lock", lockfile]


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("command", choices=("verify-sdk",))
    parser.add_argument("path", type=Path)
    parser.add_argument("--engine-lock", type=Path, default=LOCKFILE)
    args = parser.parse_args()
    probe_sdk(args.path.resolve(), args.engine_lock.resolve())
