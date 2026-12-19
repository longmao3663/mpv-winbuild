"""Build the opt-in Windows x64 libmpv 2.7 D3D11 application SDK."""
import argparse
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys

from dual_artifacts import output, require, sha
from package_mpv_hdr210 import import_libraries
from prepare import HERE, LOCK, git
from windows_app_sdk import build_app_sdk
from windows_runtime_420 import build_ffmpeg, build_libplacebo, build_prefix


PROFILE = HERE / "windows-sdk-420.lock.json"
PLACEBO = HERE / "libplacebo-420.lock.json"


def read(path):
    return json.loads(path.read_text(encoding="utf-8"))


def validate_engine(lock, profile, placebo):
    require(lock["schema"] == 1 and lock["client_api"] == "2.7",
            "Use the application's unmodified Windows libmpv 2.7 engine lock")
    require(set(lock["repositories"]) == {"mpv-src", "hdr210-gpu"} and all(
        re.fullmatch(r"[0-9a-f]{40}", rev) for rev in lock["repositories"].values()),
        "Expected two pinned, local engine repositories")
    require(re.fullmatch(r"[0-9a-f]{64}", lock["windows"]["fly_label_patch_sha256"]),
            "Invalid app patch SHA-256 pin")
    expected = {"libplacebo": {"version": placebo["version"], "git_commit": placebo["commit"],
                              "dll": placebo["windows_dll"]}, "ffmpeg": profile["ffmpeg"]}
    require(lock["windows"]["runtime_dependencies"] == expected,
            "Engine lock does not match the Windows 7.420 profile")


def check_git(path, commit, clean=True):
    require(Path(git(path, "rev-parse", "--show-toplevel")).resolve() == path,
            f"Not a repository root: {path}")
    require(git(path, "rev-parse", "HEAD") == commit, f"Wrong source revision for {path}")
    if clean:
        require(not git(path, "status", "--porcelain", "--untracked-files=no"),
                f"Tracked changes in {path}")


def runtime_env(prefix, jobs, lua=None):
    env = {k: v for k, v in os.environ.items()
           if not k.startswith(("PKG_CONFIG_", "CMAKE_PREFIX_PATH", "CMAKE_TOOLCHAIN_FILE"))
           and k not in {"CC", "CXX", "CFLAGS", "CXXFLAGS", "CPPFLAGS", "LDFLAGS", "INCLUDE", "LIB", "LIBPATH"}}
    env["PATH"] = str(prefix / "bin") + os.pathsep + env["PATH"]
    env.update(PKG_CONFIG=str(prefix / "bin/pkgconf.exe"),
               PKG_CONFIG_LIBDIR=str(prefix / "lib/pkgconfig"),
               PKG_CONFIG_PATH=str(lua) if lua else "",
               CMAKE_BUILD_PARALLEL_LEVEL=str(jobs), PYTHONDONTWRITEBYTECODE="1")
    return env


def verify_runtime(prefix, profile, placebo, env):
    dll = placebo["windows_dll"]
    shared = list((prefix / "bin").glob("libplacebo-*.dll"))
    require([p.name for p in shared] == [dll], f"Expected only {dll} in the runtime prefix")
    versions = output(env["PKG_CONFIG"], "--modversion", "libplacebo", "libavfilter", env=env).splitlines()
    require(versions == [placebo["version"], profile["libavfilter_version"]],
            f"Incompatible pkg-config versions: {versions}")
    version = output(prefix / "bin/ffmpeg.exe", "-version", env=env).splitlines()[0]
    require(re.match(r"^ffmpeg version (?:n)?" + re.escape(profile["ffmpeg"]["version"]) + r"(?:\s|[-+])", version),
            f"Incompatible FFmpeg build: {version}")
    filter_dll = prefix / "bin/avfilter-12.dll"
    require(filter_dll.is_file() and {n.lower() for n in import_libraries(filter_dll)
            if n.lower().startswith("libplacebo-")} == {dll}, f"FFmpeg is not linked exclusively to {dll}")


def logger(log):
    def execute(command, **kwargs):
        line = subprocess.list2cmdline(list(map(str, command)))
        print(line, flush=True)
        with log.open("ab") as stream:
            stream.write(("\n> " + line + "\n").encode("utf-8"))
            stream.flush()
            result = subprocess.run(command, stdout=stream, stderr=subprocess.STDOUT, **kwargs)
        if result.returncode:
            print("\n".join(log.read_text(encoding="utf-8", errors="replace").splitlines()[-35:]),
                  file=sys.stderr)
            result.check_returncode()
    return execute


def build_gpu(gpu, run, prefix, env, execute):
    build, sdk = run / "gpu-build", run / "gpu-sdk"
    execute(["cmake", "-S", gpu, "-B", build, "-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release",
             "-DHDR210_ENABLE_D3D11=ON", "-DHDR210_ENABLE_VULKAN=OFF", "-DHDR210_BUILD_SPIRV=OFF",
             f"-DLIBPLACEBO_SDK={prefix}", f"-DCMAKE_INSTALL_PREFIX={sdk}"], env=env)
    execute(["cmake", "--build", build], env=env)
    execute(["cmake", "--install", build], env=env)
    execute(["ctest", "--test-dir", build, "--no-tests=error", "--output-on-failure"], env=env)
    return sdk


def download_civetweb(mpv, env, execute):
    base = mpv / "subprojects/cinema-civetweb"
    settings = base.with_suffix(".wrap").read_text(encoding="utf-8")
    url = "https://github.com/civetweb/civetweb.git"
    pin = LOCK["civetweb"]
    require(re.search(rf"^revision\s*=\s*{pin}$", settings, re.M)
            and re.search(rf"^url\s*=\s*{re.escape(url)}$", settings, re.M)
            and re.search(r"^directory\s*=\s*cinema-civetweb$", settings, re.M),
            "Unexpected CivetWeb wrap")
    execute(["git", "init", "--quiet", base])
    execute(["git", "-C", base, "fetch", "--no-tags", "--depth=1", url, pin], env=env, timeout=120)
    execute(["git", "-C", base, "checkout", "--detach", pin])
    require(git(base, "rev-parse", "HEAD") == pin, "CivetWeb source pin mismatch")
    shutil.copy2(mpv / "subprojects/packagefiles/cinema-civetweb/meson.build", base)


def build_lua(run, cache, env, execute):
    import tarfile
    from prepare import archive

    cache.mkdir(parents=True, exist_ok=True)
    lua = run / "lua"
    lua.mkdir()
    with tarfile.open(archive(cache, "lua")) as bundle:
        bundle.extractall(lua, filter="data")
    src = lua / "lua-5.2.4/src"
    files = sorted(p for p in src.glob("*.c") if p.name not in {"lua.c", "luac.c"})
    require(bool(files), "Missing pinned Lua 5.2.4 sources")
    execute(["gcc", "-O2", "-std=gnu99", "-c", *files], cwd=lua, env=env)
    execute(["ar", "rcs", "liblua52.a", *sorted(lua.glob("*.o"))], cwd=lua, env=env)
    (lua / "lua52.pc").write_text(
        f'Name: Lua 5.2\nDescription: Lua embedded scripting\nVersion: 5.2.4\n'
        f'Cflags: -I"{src.as_posix()}"\nLibs: -L"{lua.as_posix()}" -llua52\n', encoding="utf-8")
    return lua


def configure_native(run, prefix):
    env_path = (prefix / "bin/pkgconf.exe").as_posix()
    python_path = Path(sys.executable).as_posix()
    require(all("'" not in path for path in (env_path, python_path)),
            "Meson native file paths must not contain a single quote")
    (run / "native.ini").write_text(f"[binaries]\npython3 = '{python_path}'\n"
                                    f"pkg-config = '{env_path}'\n", encoding="utf-8")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True, help="new, isolated build folder")
    parser.add_argument("--engine-lock", type=Path, required=True, help="exact Windows engine lock from YU Player")
    parser.add_argument("--fly-label-patch", type=Path, required=True)
    parser.add_argument("--mpv-source", type=Path, required=True)
    parser.add_argument("--hdr210-source", type=Path, required=True)
    parser.add_argument("--libplacebo-source", type=Path, help="omit to fetch the pinned upstream tree")
    parser.add_argument("--ffmpeg-source", type=Path, help="omit to fetch the pinned upstream tree")
    parser.add_argument("--prepared-prefix", type=Path,
                        help="reuse an already isolated and rebuilt 7.420+FFmpeg 9.0.2 Win64 SDK prefix")
    parser.add_argument("--msys-bash", type=Path,
                        help="MSYS2 usr/bin/bash.exe, required for a fresh dependency build")
    parser.add_argument("--dependency-archive", type=Path, help="optional existing verified base cache archive")
    parser.add_argument("--cache", type=Path, help="download cache for exact Lua archive")
    parser.add_argument("--jobs", type=int, default=6)
    args = parser.parse_args()
    require(os.name == "nt" and sys.maxsize > 2**32 and sys.version_info >= (3, 14),
            "Requires Windows x64 and native 64-bit Python 3.14+")
    require(1 <= args.jobs <= 32, "--jobs must be between 1 and 32")
    require(output("gcc", "-dumpmachine") == "x86_64-w64-mingw32", "Expected 64-bit MinGW GCC")
    macros = output("gcc", "-dM", "-E", "-x", "c", "-", input="#include <_mingw.h>\n")
    require(re.search(r"^#define\s+_UCRT(?:\s|$)", macros, re.M), "Expected MinGW UCRT (not MSVCRT)")
    run = args.output.resolve()
    lockfile = args.engine_lock.resolve(strict=True)
    patch = args.fly_label_patch.resolve(strict=True)
    mpv = args.mpv_source.resolve(strict=True)
    gpu = args.hdr210_source.resolve(strict=True)
    require(not run.exists(), f"Output directory already exists: {run}")
    libplacebo = args.libplacebo_source.resolve(strict=True) if args.libplacebo_source else None
    ffmpeg = args.ffmpeg_source.resolve(strict=True) if args.ffmpeg_source else None
    prefix = args.prepared_prefix.resolve(strict=True) if args.prepared_prefix else None
    bash = args.msys_bash.resolve(strict=True) if args.msys_bash else None
    if prefix:
        require(libplacebo and ffmpeg and not bash and not args.dependency_archive,
                "--prepared-prefix requires both runtime source roots, not fresh runtime build options")
    else:
        require(bash and bash.is_file(), "Pass --msys-bash for a fresh build")
        require(not any(c.isspace() for c in str(run)),
                "Use a build path without whitespace for FFmpeg configure")
    lock, profile, placebo = map(read, (lockfile, PROFILE, PLACEBO))
    validate_engine(lock, profile, placebo)
    require(sha(patch) == lock["windows"]["fly_label_patch_sha256"], "Fly label patch SHA-256 mismatch")
    check_git(mpv, lock["repositories"]["mpv-src"])
    check_git(gpu, lock["repositories"]["hdr210-gpu"])
    if libplacebo:
        subprocess.run([sys.executable, "-B", HERE / "fetch-libplacebo-420.py", libplacebo, "--verify-only"],
                       check=True)
    if ffmpeg:
        check_git(ffmpeg, profile["ffmpeg"]["git_commit"], clean=False)
    if prefix:
        verify_runtime(prefix, profile, placebo, runtime_env(prefix, args.jobs))
    run.mkdir(parents=True)
    execute = logger(run / "build.log")
    cache = args.cache.resolve() if args.cache else run / "cache"
    if not prefix:
        if args.dependency_archive:
            from restore_dependencies import restore
            restore(cache, args.dependency_archive.resolve(strict=True))
        if libplacebo is None:
            libplacebo = run / "libplacebo-source"
            execute([sys.executable, "-B", HERE / "fetch-libplacebo-420.py", libplacebo])
        prefix = build_prefix(run, cache, profile)
        configure_native(run, prefix)
        env = runtime_env(prefix, args.jobs)
        build_libplacebo(libplacebo, prefix, run, env, args.jobs, execute)
        ffmpeg = build_ffmpeg(ffmpeg, run, cache, prefix, profile, bash, env, args.jobs, execute)
        verify_runtime(prefix, profile, placebo, env)
    else:
        configure_native(run, prefix)
    env = runtime_env(prefix, args.jobs)
    lua = build_lua(run, cache, env, execute)
    env = runtime_env(prefix, args.jobs, lua)
    gpu_sdk = build_gpu(gpu, run, prefix, env, execute)
    answer = build_app_sdk(mpv, run, gpu_sdk, prefix, env, "d3d11", patch, execute, lockfile=lockfile,
                           runtime_sources={"libplacebo": libplacebo, "ffmpeg": ffmpeg},
                           civetweb=lambda mpv: download_civetweb(mpv, env, execute),
                           dependency_lock=PROFILE, jobs=args.jobs,
                           runtime_build="prepared-prefix" if args.prepared_prefix else "from-source")
    print(json.dumps(answer), flush=True)


if __name__ == "__main__":
    main()
