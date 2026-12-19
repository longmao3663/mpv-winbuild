"""Rebuild the isolated Windows libplacebo 7.420 + FFmpeg 9.0.2 runtime."""
import hashlib
import json
from pathlib import Path
import shutil
import tarfile
import tempfile

from dual_artifacts import require, sha
from fetch_mpv_sdk import BASE, fetch, install, sdk_member
from prepare import HERE, archive, git


def verified_download(cache, url, digest):
    cache.mkdir(parents=True, exist_ok=True)
    target = cache / url.rsplit("/", 1)[-1]
    if not target.exists():
        data = fetch(url)
        require(hashlib.sha256(data).hexdigest() == digest, f"Wrong downloaded SHA-256: {target.name}")
        with tempfile.NamedTemporaryFile(dir=cache, delete=False) as tmp:
            tmp.write(data)
        Path(tmp.name).replace(target)
    require(sha(target) == digest, f"Wrong cached SHA-256: {target.name}")
    return target


def extract(archive_path, dest, predicate):
    with tarfile.open(archive_path) as contents:
        contents.extractall(dest, members=[m for m in contents if predicate(m)], filter="data")


def build_prefix(run, cache, package_profile):
    """Install the pinned base SDK but never install the previous FFmpeg or libplacebo."""
    package_file = HERE / "packages.json"
    require(sha(package_file) == package_profile["base_packages_sha256"], "Base package lock changed")
    package_cache = cache / "packages"
    package_cache.mkdir(parents=True, exist_ok=True)
    excluded = {"mingw-w64-ucrt-x86_64-" + name for name in ("ffmpeg", "libplacebo")}
    packages = [p for p in json.loads(package_file.read_text(encoding="utf-8")) if p["name"] not in excluded]
    install(run, packages, package_cache)
    for pkg in packages:
        if pkg["name"] == "mingw-w64-ucrt-x86_64-glib2":
            extract(package_cache / pkg["file"], run,
                    lambda m: m.name == "ucrt64/lib/glib-2.0/include/glibconfig.h")
    for key, spec in package_profile["extra_packages"].items():
        url = ("https://repo.msys2.org/msys/x86_64/" if key in {"make", "diffutils"} else BASE) + spec["file"]
        package = verified_download(package_cache, url, spec["sha256"])
        if key == "make":
            extract(package, run / "msys-tools", lambda m: m.name == "usr/bin/make.exe")
        elif key == "diffutils":
            extract(package, run / "msys-tools", lambda m: m.name == "usr/bin/cmp.exe")
        elif key == "xxhash":
            extract(package, run,
                    lambda m: sdk_member(m) or m.name == "ucrt64/lib/libxxhash.a" or
                              m.name.startswith("ucrt64/share/licenses/xxhash/"))
        else:
            extract(package, run / "ffmpeg-deps", sdk_member)
    extract(archive(cache, "headers"), run / "ffmpeg-deps",
            lambda m: m.name.startswith("ucrt64/include/"))
    return run / "ucrt64"


def build_libplacebo(source, prefix, run, env, jobs, execute):
    build = run / "libplacebo-build"
    flags = ["-D" + name + "=enabled" for name in
             ("vulkan", "d3d11", "opengl", "vk-proc-addr", "gl-proc-addr",
              "shaderc", "lcms", "dovi", "libdovi", "xxhash")]
    execute(["meson", "setup", build, source, "--native-file", run / "native.ini",
             "--wrap-mode=nodownload", "--buildtype=release", "--default-library=shared",
             "--prefix", prefix, "--bindir", "bin", "--libdir", "lib", "-Dtests=true",
             "-Dglslang=disabled", "-Dunwind=disabled", "-Ddemos=false", *flags], env=env)
    execute(["meson", "compile", "-C", build, "-j", str(jobs)], env=env)
    execute(["meson", "test", "-C", build, "--print-errorlogs", "--no-rebuild"], env=env)
    execute(["meson", "install", "-C", build, "--no-rebuild"], env=env)


def ffmpeg_checkout(source, run, cache, profile, execute):
    checkout = run / "ffmpeg-source"
    expected = profile["ffmpeg"]["git_commit"]
    if source is None:
        execute(["git", "init", "--quiet", checkout])
        tag = "refs/tags/n" + profile["ffmpeg"]["version"]
        execute(["git", "-C", checkout, "fetch", "--no-tags", "--depth=1",
                 profile["ffmpeg_repository"], f"{tag}:{tag}"], timeout=180)
    else:
        execute(["git", "clone", "--local", "--no-hardlinks", "--no-checkout", source, checkout])
    # Check out LF text for the MSYS2 shell, regardless of the user's Git core.autocrlf.
    execute(["git", "-C", checkout, "config", "core.autocrlf", "false"])
    execute(["git", "-C", checkout, "checkout", "--detach", expected])
    require(git(checkout, "rev-parse", "HEAD") == expected and
            git(checkout, "rev-parse", "refs/tags/n" + profile["ffmpeg"]["version"] + "^{}") == expected,
            "Wrong FFmpeg revision or missing pinned release tag")
    patch = HERE / "windows-420/ffmpeg-frei0r-relocation.patch"
    execute(["git", "-C", checkout, "apply", "--check", patch])
    execute(["git", "-C", checkout, "apply", patch])
    base = "https://raw.githubusercontent.com/msys2/MINGW-packages/" + profile["msys2_recipe"]
    for name, digest in profile["msys2_overlay_files"].items():
        src = verified_download(cache / "ffmpeg-overlay", f"{base}/mingw-w64-ffmpeg/{name}", digest)
        shutil.copy2(src, checkout / "libavfilter" / name)
    return checkout


def build_ffmpeg(source, run, cache, prefix, profile, bash, env, jobs, execute):
    checkout = ffmpeg_checkout(source, run, cache, profile, execute)
    helper = HERE / "windows-420/build-ffmpeg.sh"
    compiler = Path(shutil.which("gcc.exe") or shutil.which("gcc")).resolve().parent
    env = dict(env, MSYS2_ENV_CONV_EXCL="PKG_CONFIG_LIBDIR",
               MSYSTEM="UCRT64")
    execute([bash, "--noprofile", "--norc", helper.as_posix(), run.as_posix(),
             checkout.as_posix(), prefix.as_posix(), compiler.as_posix(), str(jobs)], env=env)
    return checkout
