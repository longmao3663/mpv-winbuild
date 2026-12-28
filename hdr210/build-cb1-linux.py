#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Build the separate experimental CB1/native/HDR210 Linux stack in an approved root."""
import argparse
import importlib.util
import hashlib
import sys
sys.dont_write_bytecode = True
import json
import os
from pathlib import Path
import subprocess

HERE=Path(__file__).resolve().parent
LOCK=json.loads((HERE/"cb1-development.lock.json").read_text())
INTEGRATION=LOCK["integration"]
spec=importlib.util.spec_from_file_location("native_build",HERE/"build-dv-linux.py")
native=importlib.util.module_from_spec(spec)
spec.loader.exec_module(native)

def run(*argv,env=None,cwd=None):
    return native.run(argv,env=env,cwd=cwd)

def check_source(root):
    src={}
    for name,info in LOCK["source"].items():
        if not info.get("revision"):
            raise RuntimeError(f"unqualified revision: {name}")
        repo=root/info["path"]
        native.verify_git(repo,info["revision"])
        if "tree" in info and native.out("git","-C",repo,"rev-parse","HEAD^{tree}")!=info["tree"]:
            raise RuntimeError(f"{name}: source tree mismatch")
        src[name]=repo
    for path,rev in LOCK["libplacebo_submodules"].items():
        native.verify_git(src["libplacebo"]/path,rev)
    return src

def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--root",type=Path,required=True,help="existing approved root with distinct CB1 checkouts")
    p.add_argument("--stage",choices=("deps","libplacebo","core","mpv","embedded","preflight"),required=True,
                   help="deps builds FFmpeg and libplacebo; libplacebo resumes only that dependency")
    p.add_argument("--jobs",type=int,default=2)
    p.add_argument("--profile",choices=("qa","full"),default="qa")
    p.add_argument("--vulkan-sdk",type=Path)
    p.add_argument("--compiler-sdk",type=Path,help="optional SDK with usr/include and usr/lib/x86_64-linux-gnu")
    p.add_argument("--hdr210-sdk",type=Path,help="authorized separate SDK rebuilt against this CB1 libplacebo")
    p.add_argument("--stock-ffmpeg-include",type=Path,help="same-version real stock FFmpeg headers, required for core ABI rejection test")
    p.add_argument("--rpath-link",type=Path)
    p.add_argument("--run-core-tests",action="store_true",help="run complete CB1 test suite; GPU/fixture qualification may require the appropriate environment")
    a=p.parse_args()
    if a.jobs<1:p.error("jobs must be positive")
    root=a.root.resolve(strict=True)
    src=check_source(root)
    if hashlib.sha256((HERE/"dv-qa/ffmpeg-profile.json").read_bytes()).hexdigest()!=INTEGRATION["ffmpeg_profile_sha256"]:
        raise RuntimeError("QA FFmpeg build options do not match locked profile")
    ports=root/"ports";build=ports/"builds";deps=ports/"deps"
    ff=deps/"ffmpeg";lp=ports/"deps-libplacebo-cb1";core=deps/"cb1";mpv=deps/"mpv-cb1"
    for path in (build,deps):path.mkdir(exist_ok=True)
    env=os.environ.copy()
    env["PKG_CONFIG_PATH"]=os.pathsep.join(str(x/"lib/pkgconfig") for x in (core,lp,ff))+os.pathsep+env.get("PKG_CONFIG_PATH","")
    env["LD_LIBRARY_PATH"]=os.pathsep.join(str(x/"lib") for x in (lp,ff))+os.pathsep+env.get("LD_LIBRARY_PATH","")
    env["PATH"]=str(ff/"bin")+os.pathsep+env["PATH"]
    if a.rpath_link:
        linkdir=a.rpath_link.resolve(strict=True)
        env["LDFLAGS"]=f"-Wl,-rpath-link,{linkdir} "+env.get("LDFLAGS","")
    vk_headers=src["libplacebo"]/"3rdparty/Vulkan-Headers/include"
    if a.stage=="deps":
        b=build/"ffmpeg";b.mkdir(exist_ok=True)
        ffopt=native.QA["ffmpeg_options"] if a.profile=="qa" else [
            "--enable-shared","--disable-static","--enable-pic","--enable-gpl",
            "--enable-libdrm","--enable-vaapi","--enable-vulkan","--enable-zlib","--disable-doc"]
        run(src["ffmpeg"]/"configure",f"--prefix={ff}",*ffopt,f"--extra-cflags=-I{vk_headers}",cwd=b,env=env)
        run("make",f"-j{a.jobs}",cwd=b,env=env)
        run("make","install",cwd=b,env=env)
    if a.stage in ("deps","libplacebo"):
        opts=["-Dvulkan=enabled","-Dvk-proc-addr=enabled","-Dopengl=enabled",
              "-Dd3d11=disabled","-Dlcms=enabled","-Ddovi=enabled","-Dlibdovi=disabled",
              "-Dglslang=enabled","-Dshaderc=disabled","-Dunwind=disabled",
              "-Dxxhash=disabled","-Ddemos=false","-Dtests=true","-Dprefer_static=false"]
        if a.vulkan_sdk:opts.append(f"-Dvulkan-sdk={a.vulkan_sdk.resolve(strict=True)}")
        cflags=f"-I{vk_headers}"
        if a.compiler_sdk:
            sdk=a.compiler_sdk.resolve(strict=True)
            cflags+=f" -I{(sdk/'usr/include').resolve(strict=True)}"
            libdir=(sdk/"usr/lib/x86_64-linux-gnu").resolve(strict=True)
            lib=f"-L{libdir}"
            # Meson's static find_library probes use compiler search directories
            # rather than only -L link arguments. Expose the same isolated SDK
            # to the GCC search-dir probe (including glslang's static archive).
            env["LIBRARY_PATH"]=os.pathsep.join(
                str(x) for x in (libdir,env.get("LIBRARY_PATH")) if x)
            opts.extend([f"-Dc_link_args={lib}",f"-Dcpp_link_args={lib}"])
        opts.extend([f"-Dc_args={cflags}",f"-Dcpp_args={cflags}"])
        native.meson_build(src["libplacebo"],ports/"build-libplacebo-cb1",lp,opts,env,a.jobs,clearcache=True)
        print("CB1 libplacebo built. Rebuild the separately authorized HDR210 SDK with exactly this libplacebo before mpv.")
        return
    if a.stage=="core":
        if not a.stock_ffmpeg_include:p.error("--stock-ffmpeg-include required")
        run("cmake","-S",src["cb1"],"-B",ports/"build-cb1-core","-G","Ninja",
            "-DCMAKE_BUILD_TYPE=Release",f"-DCMAKE_INSTALL_PREFIX={core}","-DCMAKE_INSTALL_LIBDIR=lib",
            f"-DCMAKE_PREFIX_PATH={ff};{lp}",
            "-DCB1_INSTALL_SDK=ON","-DCB1_BUILD_TESTS=ON","-DCB1_PORT_TESTS=ON",
            f"-DCB1_PORT_STOCK_INCLUDE={a.stock_ffmpeg_include.resolve(strict=True)}",
            "-DCB1_ENABLE_HDR10_AI=OFF",env=env)
        run("cmake","--build",ports/"build-cb1-core","--parallel",a.jobs,env=env)
        run("ctest","--test-dir",ports/"build-cb1-core","--output-on-failure",
            "-R","cb1_sdk_host_contract|trim_contract|ffmpeg_port_abi|ffmpeg_port_stock_header_rejected",env=env)
        if a.run_core_tests:run("ctest","--test-dir",ports/"build-cb1-core","--output-on-failure",env=env)
        run("cmake","--install",ports/"build-cb1-core",env=env)
        print("Core SDK installed. Pinned historical producer/cumulative extraction/frozen reference qualifications are not implied.")
        return
    if not a.hdr210_sdk:p.error("--hdr210-sdk required for mpv/preflight")
    hdr=a.hdr210_sdk.resolve(strict=True)
    env["LD_LIBRARY_PATH"]=str(hdr/"lib")+os.pathsep+env["LD_LIBRARY_PATH"]
    check=["python3","-B",HERE/"check-cb1-linux.py","--ffmpeg-lib",ff/"lib",
           "--placebo-lib",lp/"lib","--hdr210-lib",hdr/"lib","--ffmpeg",ff/"bin/ffmpeg"]
    run(*check,"--deps-only",env=env)
    if a.stage in ("mpv","embedded"):
        embedded=a.stage=="embedded"
        civet=src["mpv"]/"subprojects/cinema-civetweb"
        native.verify_git(civet,INTEGRATION["civetweb"])
        if (civet/"meson.build").read_bytes()!=(src["mpv"]/"subprojects/packagefiles/cinema-civetweb/meson.build").read_bytes():
            raise RuntimeError("CivetWeb wrapper mismatch")
        opts=["-Dcb1-adapter=enabled","-Dgpl=true","-Ddefault_library=shared",
              "-Dhdr210=enabled",f"-Dhdr210-sdk={hdr}","-Dvulkan=enabled","-Dx11=enabled","-Dwayland=enabled",
              "-Ddrm=enabled","-Dvaapi=enabled","-Dvaapi-drm=enabled","-Dvaapi-wayland=disabled",
              "-Dgl=enabled","-Dgl-x11=disabled","-Dplain-gl=enabled","-Dvdpau=disabled","-Duchardet=disabled",
              "-Dlibbluray=enabled","-Dalsa=enabled","-Dpulse=enabled","-Ddvdnav=disabled","-Ddvda=disabled",
              "-Dlibmpv=true",f"-Dcplayer={str(not embedded).lower()}",
              "-Dlua=disabled" if embedded else "-Dlua=luajit",
              "-Dlcms2=enabled","-Dlibavdevice=enabled",
              "-Dmanpage-build=disabled","-Dhtml-build=disabled","-Dpdf-build=disabled",
              f"-Dtests={str(not embedded).lower()}"]
        if a.rpath_link:opts.append(f"-Dc_link_args=-Wl,-rpath-link,{linkdir}")
        if embedded:
            native.meson_build(src["mpv"],root/"yu-sdk-embedded-build",
                               root/"yu-sdk-embedded",opts,env,a.jobs)
            return
        native.meson_build(src["mpv"],build/"mpv-cb1",mpv,opts,env,a.jobs)
    run(*check,"--mpv",build/"mpv-cb1/mpv","--libmpv",build/"mpv-cb1/libmpv.so.2.7.0",env=env)
if __name__=="__main__":
    main()
