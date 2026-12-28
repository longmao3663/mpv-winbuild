#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Build the pinned native Dolby Vision development stack; no release publishing."""
import argparse, json, os, subprocess
from pathlib import Path

HERE = Path(__file__).resolve().parent
LOCK = json.loads((HERE / "dv-development.lock.json").read_text())
QA = json.loads((HERE / "dv-qa/ffmpeg-profile.json").read_text())

def out(*args):
    return subprocess.check_output([str(x) for x in args], text=True).strip()

def run(args, env=None, cwd=None):
    subprocess.run([str(x) for x in args], env=env, cwd=cwd, check=True)

def verify_git(path, revision):
    if out("git", "-C", path, "rev-parse", "HEAD") != revision:
        raise RuntimeError(f"unexpected source revision: {path}")
    if out("git", "-C", path, "status", "--porcelain", "-uno"):
        raise RuntimeError(f"tracked source changes present: {path}")

def meson_build(source, build, prefix, options, env, jobs, *, clearcache=False):
    args = ["meson", "setup", build, source, "--prefix", prefix, "--libdir", "lib",
            "--buildtype=release", "--wrap-mode=nodownload", *options]
    if (build / "meson-private/coredata.dat").exists():
        args.insert(2, "--reconfigure")
        if clearcache:
            args.insert(3, "--clearcache")
    run(args, env=env)
    run(["ninja", "-C", build, f"-j{jobs}"], env=env)
    run(["meson", "install", "-C", build, "--no-rebuild"], env=env)

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", required=True, type=Path,
                        help="existing approved root containing src/{mpv,ffmpeg,libplacebo}")
    parser.add_argument("--stage", choices=["deps","mpv","preflight"], required=True)
    parser.add_argument("--jobs", type=int, default=2)
    parser.add_argument("--profile", choices=["qa","full"], default="qa")
    parser.add_argument("--vulkan-sdk", type=Path, help="Vulkan/glslang SDK, if needed")
    parser.add_argument("--hdr210-sdk", type=Path, help="authorized, separately rebuilt SDK; required for mpv/preflight")
    a = parser.parse_args()
    root = a.root.resolve(strict=True); src=root/"src"; b=root/"builds"; deps=root/"deps"
    if a.jobs<1: parser.error("--jobs must be >=1")
    for name in ("mpv", "ffmpeg", "libplacebo"):
        rev=LOCK.get("candidate_"+name, LOCK["base"][name]["revision"])
        verify_git(src/name,rev)
    for sub,revision in LOCK["libplacebo_submodules"].items():
        verify_git(src/"libplacebo"/sub,revision)
    # Build prefixes only under the caller-selected root, never /usr.
    for directory in (b,deps):
        directory.mkdir(exist_ok=True)
    env=os.environ.copy()
    fl=deps/"ffmpeg"; pl=deps/"libplacebo"; ml=deps/"mpv"
    env["PKG_CONFIG_PATH"]=os.pathsep.join(map(str,[fl/"lib/pkgconfig",pl/"lib/pkgconfig"])) + os.pathsep+env.get("PKG_CONFIG_PATH","")
    env["LD_LIBRARY_PATH"]=os.pathsep.join(map(str,[fl/"lib",pl/"lib"])) + os.pathsep+env.get("LD_LIBRARY_PATH","")
    headers=src/"libplacebo/3rdparty/Vulkan-Headers/include"
    if a.stage=="deps":
        bb=b/"ffmpeg"; bb.mkdir(exist_ok=True)
        opts=QA["ffmpeg_options"] if a.profile=="qa" else ["--enable-shared","--disable-static","--enable-pic","--enable-gpl","--enable-libdrm","--enable-vaapi","--enable-vulkan","--enable-zlib","--disable-doc"]
        args=[src/"ffmpeg/configure",f"--prefix={fl}",*opts,f"--extra-cflags=-I{headers}"]
        run(args, env=env, cwd=bb)
        run(["make",f"-j{a.jobs}"],env=env,cwd=bb);run(["make","install"],env=env,cwd=bb)
        opts=["-Dvulkan=enabled","-Dopengl=enabled","-Dlcms=enabled","-Ddovi=enabled","-Dlibdovi=disabled","-Dglslang=enabled","-Dshaderc=disabled","-Ddemos=false","-Dtests=false","-Dprefer_static=true"]
        if a.vulkan_sdk: opts += [f"-Dvulkan-sdk={a.vulkan_sdk.resolve(strict=True)}"]
        meson_build(src/"libplacebo",b/"libplacebo",pl,opts,env,a.jobs)
        print("Dependencies built. Rebuild the authorized external HDR210 SDK against this prefix before stage mpv.")
        return
    if not a.hdr210_sdk:parser.error("--hdr210-sdk is required for the mpv/preflight stage")
    sdk=a.hdr210_sdk.resolve(strict=True)
    env["LD_LIBRARY_PATH"]=str(sdk/"lib")+os.pathsep+env["LD_LIBRARY_PATH"]
    if a.stage=="mpv":
        civet=src/"mpv/subprojects/cinema-civetweb"
        verify_git(civet,LOCK["civetweb"])
        if (civet/"meson.build").read_bytes() != (src/"mpv/subprojects/packagefiles/cinema-civetweb/meson.build").read_bytes():
            raise RuntimeError("CivetWeb wrapper mismatch")
        opts=["-Ddefault_library=shared","-Dhdr210=enabled",f"-Dhdr210-sdk={sdk}",
              "-Dvulkan=enabled","-Dx11=enabled","-Dwayland=enabled","-Ddrm=enabled",
              "-Dvaapi=enabled","-Dvaapi-drm=enabled","-Dgl=enabled","-Dplain-gl=enabled",
              "-Dlibmpv=true","-Dcplayer=true","-Dlua=luajit","-Dlcms2=enabled",
              "-Dmanpage-build=disabled","-Dtests=true"]
        meson_build(src/"mpv",b/"mpv",ml,opts,env,a.jobs)
    run(["python3",HERE/"check-dv-linux.py","--mpv",b/"mpv/mpv",
         "--libmpv",b/"mpv/libmpv.so.2.7.0","--ffmpeg",fl/"bin/ffmpeg",
         "--ffmpeg-lib",fl/"lib","--placebo-lib",pl/"lib","--hdr210-lib",sdk/"lib"],env=env)

if __name__=="__main__":
    main()
