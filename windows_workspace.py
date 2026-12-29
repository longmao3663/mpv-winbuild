"""Windows x64 development build; no physical display changes, signing or packaging."""
import argparse
import contextlib
import datetime
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess as sp
import sys
import uuid
import struct

REPOS = ("mpv-winbuild","ffmpeg","libplacebo","cb1","hdr210-gpu","mpv","yuplayer","libbluray")
F = Path(__file__).resolve()
def git(repo,*args):
    return sp.check_output(["git","-c","safe.directory="+repo.as_posix(),"-C",str(repo),*args],text=True,encoding="utf-8").strip()
def digest(path):
    h=hashlib.sha256()
    with open(path,"rb") as f:
        for block in iter(lambda:f.read(1<<20),b""): h.update(block)
    return h.hexdigest()
def inside(root,rel):
    p=root/rel
    if Path(rel).is_absolute() or ".." in Path(rel).parts or not p.is_relative_to(root) or p.resolve()!=p: raise ValueError(f"redirected workspace path: {p}")
    return p
def save(path,obj):
    tmp=path.with_suffix("."+uuid.uuid4().hex+".tmp")
    tmp.write_text(json.dumps(obj,indent=2,sort_keys=True)+"\n",encoding="utf-8")
    os.replace(tmp,path)
def tool(name):
    x=shutil.which(name)
    if not x: raise ValueError(f"tool not found: {name}")
    return Path(x).resolve()
def state(root):
    repos={}
    for name in REPOS:
        p=inside(root,Path("src")/name)
        head=git(p,"rev-parse","HEAD")
        if git(p,"symbolic-ref","--short","HEAD")!="br_dev_dv" or head!=git(p,"rev-parse","origin/br_dev_dv"):
            raise ValueError(f"{name}: requires clean synchronized br_dev_dv (run init_workspace.py)")
        if git(p,"status","--porcelain","--untracked-files=normal"): raise ValueError(f"{name}: local changes")
        repos[name]=head
    return repos
def attest_selected(paths,heads):
    """Validate selected source epochs/locks, not just the bootstrap baseline."""
    from windows_tasks import clean_source, nested_spec, verify_nested
    for name,repo in paths.items():
        if git(repo,"rev-parse","HEAD")!=heads[name]:raise ValueError("source changed during job: "+name)
        clean_source(repo);verify_nested(repo,nested_spec(repo))
    builder=paths["mpv-winbuild"]/"hdr210";app=paths["yuplayer"]/"scripts/linux"
    def read(p):return json.loads(p.read_text(encoding="utf-8"))
    for n in ("cb1-development.lock.json","cb1-full.lock.json"):
        lock=read(builder/n)
        if lock!=read(app/n):raise ValueError(n+": selected source lock copies differ")
        for repo,entry in lock["source"].items():
            if heads[repo]!=entry["revision"] or git(paths[repo],"rev-parse","HEAD^{tree}")!=entry["tree"]:raise ValueError(n+": selected dependency is not locked: "+repo)
        for rel,sha in lock["libplacebo_submodules"].items():
            if git(inside(paths["libplacebo"],rel),"rev-parse","HEAD")!=sha:raise ValueError("selected libplacebo submodule mismatch")
        if git(paths["mpv"]/"subprojects/cinema-civetweb","rev-parse","HEAD")!=lock["integration"]["civetweb"]:raise ValueError("selected CivetWeb mismatch")
    for repo,lock in (("hdr210-gpu",read(app/"cb1-private-sdk.lock.json")["hdr210"]),("libbluray",read(app/"libbluray-source.lock.json"))):
        if heads[repo]!=lock["revision"] or git(paths[repo],"rev-parse","HEAD^{tree}")!=lock["tree"]:raise ValueError("selected provider is not locked: "+repo)
        for rel,sha in lock.get("submodules",{}).items():
            if git(inside(paths[repo],rel),"rev-parse","HEAD")!=sha:raise ValueError("selected provider submodule mismatch")
def bootstrap(root):
    import importlib.util
    spec=importlib.util.spec_from_file_location("yu_root_init",inside(root,"init_workspace.py"))
    init=importlib.util.module_from_spec(spec);spec.loader.exec_module(init)
    return init
def run(argv,env,log,cwd=None):
    cmd=list(map(str,argv))
    print(">",sp.list2cmdline(cmd),flush=True)
    with log.open("ab") as out:
        out.write(("\n> "+sp.list2cmdline(cmd)+"\n").encode());out.flush()
        rc=sp.run(cmd,env=env,cwd=cwd,stdout=out,stderr=sp.STDOUT).returncode
    if rc:
        print(log.read_bytes()[-5000:].decode(errors="replace"),file=sys.stderr)
        raise RuntimeError(f"{Path(cmd[0]).name} returned {rc}; see {log}")
def regular(p):
    if not p.is_file(): raise ValueError(f"missing required input: {p}")
    return p
def build(root,out,a,heads,paths=None):
    from windows_dependencies import verify as verify_deps, prefix_probe
    paths=paths or {n:root/"src"/n for n in REPOS}
    if a.reuse_root and a.deps_root:raise ValueError("choose only one dependency mode")
    reuse_current=getattr(a,"reuse_current_producers",None)
    if reuse_current and (a.reuse_root or not a.source_ffmpeg or a.incremental or a.reconfigure or not a.current_producer_receipt_sha256):
        raise ValueError("Explicit current source producer reuse requires verified dependency pack, source graph and receipt SHA; excludes cache/legacy modes")
    if not reuse_current and getattr(a,"current_producer_receipt_sha256",None):raise ValueError("Current producer receipt SHA requires an origin job")
    if a.reuse_root:
        deps=(Path(a.reuse_root)/"deps").resolve(strict=True)
        provenance={"mode":"legacy-explicit","source_build_acceptance":False}
    else:
        deps=Path(a.deps_root or root/"deps/toolchains/windows-x64").resolve(strict=True)
        provenance={"mode":"verified-import",**verify_deps(deps),"pkgconf":prefix_probe(deps)}
    gcc=Path(a.gcc).resolve(strict=True)
    if gcc.name.lower()!="gcc.exe": raise ValueError("--gcc must select UCRT64 gcc.exe")
    up=deps/"ucrt64"; lp=deps/"lp-msys"; lua=deps/"lua52-msys"
    tools={x:tool(x) for x in ("meson.exe","ninja.exe","cmake.exe","ctest.exe")}
    pc=regular(up/"bin/pkgconf.exe"); tools.update(gcc=gcc,pkgconf=pc)
    runid=datetime.datetime.now().strftime("%Y%m%d-%H%M%S")+"-"+uuid.uuid4().hex[:6]
    job=inside(out,Path("build")/runid); job.mkdir(parents=True)
    log=job/"build.log"; prefix=job/"prefix"; cb=prefix/"cb1"; hdr=prefix/"hdr210"
    receipt={"schema":1,"id":runid,"profile":"qa","resources":{"compiler_jobs":a.jobs,"cmake_meson_concurrent_links":1,"parallel_native_stages":1},"state":"building","sources":heads,"builder_revision":git(F.parent,"rev-parse","HEAD"),
             "builder_files":{n:digest(F.parent/n) for n in ("windows_workspace.py","windows_dependencies.py","windows_ffmpeg.sh","build.py")},"tools":{k:{"path":str(v),"sha256":digest(v)} for k,v in tools.items()},
             "rebuilt":["libplacebo","hdr210-gpu","cb1","mpv"],"reused":["FFmpeg development libraries","libplacebo external build dependencies","libbluray runtime ABI","external toolchain/dependencies"],
             "all_components_rebuilt":False,"physical_output_tested":False,"dependency_inputs":provenance}
    cache_exe=None
    if a.ccache:
        cache_exe=regular(Path(a.ccache).resolve(strict=True))
        if cache_exe.name.lower()!="ccache.exe":raise ValueError("--ccache requires the chosen ccache.exe")
        receipt["tools"]["ccache"]={"path":str(cache_exe),"sha256":digest(cache_exe)}
    save(job/"receipt.json",receipt)
    env=os.environ.copy()
    for key in ("CFLAGS","CPPFLAGS","LDFLAGS","CXXFLAGS","CC","CXX","CMAKE_TOOLCHAIN_FILE","PKG_CONFIG_SYSROOT_DIR","MESON_PACKAGE_CACHE_DIR"):env.pop(key,None)
    bins=[hdr/"bin",lp/"bin",lua/"bin",up/"bin",gcc.parent,Path(sys.executable).parent,tools["meson.exe"].parent,tools["ninja.exe"].parent,tool("git.exe").parent]
    env.update(PATH=os.pathsep.join(map(str,bins))+os.pathsep+str(Path(os.environ["SystemRoot"])/"System32")+os.pathsep+os.environ["SystemRoot"],
               CCACHE_DISABLE="1",PKG_CONFIG=str(pc),PKG_CONFIG_PATH=os.pathsep.join(str(p/"lib/pkgconfig") for p in (cb,lp,lua,up)))
    if cache_exe:
        for key in tuple(env):
            if key.startswith("CCACHE_"):env.pop(key,None)
        cache=inside(out,"cache/compiler");cache.mkdir(parents=True,exist_ok=True)
        env.update(CCACHE_DIR=str(cache),CCACHE_COMPILERCHECK="content",CCACHE_BASEDIR=str(root))
        run([cache_exe,"--show-stats"],env,log)
    env["PKG_CONFIG_LIBDIR"]=env["PKG_CONFIG_PATH"]
    env["TMP"]=env["TEMP"]=str(job/"tmp"); (job/"tmp").mkdir()
    def go(*args): run(args,env,log)
    ninja=tools["ninja.exe"]; cmake=tools["cmake.exe"]; meson=tools["meson.exe"]
    def cm(name,source,dest,*extra):
        d=job/name
        go(cmake,"-S",source,"-B",d,"-G","Ninja",f"-DCMAKE_C_COMPILER={gcc}",f"-DCMAKE_MAKE_PROGRAM={ninja}",
           *([f"-DCMAKE_C_COMPILER_LAUNCHER={cache_exe}",f"-DCMAKE_CXX_COMPILER_LAUNCHER={cache_exe}"] if cache_exe else []),
           "-DCMAKE_JOB_POOLS=yu_link=1","-DCMAKE_JOB_POOL_LINK=yu_link",f"-DPKG_CONFIG_EXECUTABLE={pc}",f"-DCMAKE_INSTALL_PREFIX={dest}","-DCMAKE_BUILD_TYPE=Release",*extra)
        go(cmake,"--build",d,"--parallel",a.jobs);go(cmake,"--install",d)
    try:
        reuse={}
        for n in ("libavcodec","libavformat","libavutil","libplacebo","libbluray","lua52"):
            v=sp.check_output([pc,"--modversion",n],env=env,text=True).strip()
            d=Path(sp.check_output([pc,"--variable=pcfiledir",n],env=env,text=True).strip())
            reuse[n]={"version":v,"pc":str(d/f"{n}.pc"),"sha256":digest(d/f"{n}.pc")}
        receipt["dependency_metadata"]=reuse
        native=job/"native.ini"
        items={"c":gcc,"cpp":gcc.with_name("g++.exe"),"ar":gcc.with_name("gcc-ar.exe"),"strip":gcc.with_name("strip.exe"),"windres":gcc.with_name("windres.exe"),"pkg-config":pc,"python3":Path(sys.executable)}
        if any("'" in str(v) for v in items.values()): raise ValueError("Apostrophe in native tool path is unsupported")
        def binary(k,v):
            if cache_exe and k in {"c","cpp"}:
                if "'" in cache_exe.as_posix():raise ValueError("Apostrophe in ccache path")
                return f"['{cache_exe.as_posix()}', '{v.as_posix()}']"
            return f"'{v.as_posix()}'"
        native.write_text("[binaries]\n"+"".join(f"{k} = {binary(k,v)}\n" for k,v in items.items()),encoding="utf-8")
        # Incremental producer state stays in this task/profile; per-job stage
        # still checks producer hashes and records actual generations.
        increment=a.incremental or a.reconfigure
        if increment:
            if a.reuse_root or not a.source_ffmpeg:raise ValueError("incremental requires verified dependencies and all sources")
            from windows_incremental_producers import setup, build_lp, build_bd, build_ff, verify_snapshot, finish_transaction
            inc=inside(out,"cache/native-producers")
            bash=regular(Path(a.msys_root).resolve()/"usr/bin/bash.exe")
            make=up.parent/"msys-tools/usr/bin/make.exe"
            if not make.is_file():make=regular(bash.with_name("make.exe"))
            nasm=tool("nasm.exe")
            env,identity,roots,files=setup(inc,env,deps,gcc,Path(a.msys_root).resolve(),{**tools,"bash":bash},cache_exe,make,nasm,provenance)
            snapshot_env=env.copy()
            receipt["incremental_producers"]={}
            receipt["incremental_tool_identity"]=identity
            receipt["builder_files"].update({name:digest(F.parent/name) for name in ("windows_incremental_producers.py","windows_incremental.py","windows_meson_cache.py","windows_bluray.py")})
            from windows_noop import request_contract, match, tracked_source_fingerprints
            from windows_incremental import hash_json
            receipt["builder_files"].update({name:digest(F.parent/name) for name in ("windows_noop.py","windows_cohort.py")})
            request=request_contract(receipt,a,deps,native,identity,paths)
            receipt["build_request_contract"]=request
            previous=match(out,request,reconfigure=a.reconfigure)
            if previous is not None:
                nr=json.loads((previous/"receipt.json").read_text())
                if nr.get("incremental_post_identity_sha256")!=hash_json(identity):raise ValueError("Prior native post verification differs")
                if previous!=verified(out,heads):raise ValueError("Prior native pointer changed")
                clean=env.copy();clean["PATH"]=str(Path(os.environ["SystemRoot"])/"System32")
                oldstage=previous/"stage"
                run([oldstage/"mpv.com","--no-config","--no-terminal","--vo=null","--ao=null","--frames=3","av://lavfi:testsrc2=size=160x90:rate=24"],clean,log,oldstage)
                run([sys.executable,"-B",paths["yuplayer"]/"scripts/windows/verify_dv_runtime_abi.py",oldstage],clean,log,oldstage)
                run([sys.executable,"-B",F.parent/"hdr210/check-dv-windows.py","--sdk",previous/"sdk","--native-qa","--manifest-sha256",nr["native_sdk"]["manifest_sha256"]],clean,log,oldstage)
                receipt["incremental_post_identity_sha256"]=verify_snapshot(deps,identity,roots,files,snapshot_env)
                if tracked_source_fingerprints(paths)!=request["source_tree_fingerprints"]:raise ValueError("Source bytes changed during no-op verification")
                attest_selected(paths,heads)
                receipt.update(state="passed-noop",rebuilt=[],native_job=previous.name,native_receipt_sha256=digest(previous/"receipt.json"),
                               tests=["verified previous native stage and SDK","actual null output and DV ABI/source probes"])
                save(job/"receipt.json",receipt);print("Verified no-change, reused native job:",previous/"stage/mpv.com")
                return

        options=("--wrap-mode=nodownload","--buildtype=release","-Dbackend_max_links=1",
           "--libdir=lib","--bindir=bin","-Ddefault_library=shared","-Dtests=false","-Ddemos=false",
           "-Dglslang=disabled","-Dunwind=disabled","-Dvulkan=enabled","-Dd3d11=enabled","-Dopengl=enabled","-Dvk-proc-addr=enabled","-Dgl-proc-addr=enabled",
           "-Dshaderc=enabled","-Dlcms=enabled","-Ddovi=enabled","-Dlibdovi=enabled","-Dxxhash=enabled")
        if reuse_current:
            from windows_current_producers import import_current
            from windows_cohort import pkgconfig_view
            bash=regular(Path(a.msys_root).resolve()/"usr/bin/bash.exe")
            make=up.parent/"msys-tools/usr/bin/make.exe"
            if not make.is_file():make=regular(bash.with_name("make.exe"))
            nasm=tool("nasm.exe")
            lp,bd,ff,current=import_current(reuse_current,a.current_producer_receipt_sha256,job,paths,heads,deps,provenance,tools,gcc,make,nasm,F.parent)
            receipt["verified_current_source_producers"]=current
            receipt["ffmpeg_from_source"]=current["ffmpeg_from_source"]
            receipt["libbluray_from_source"]=current["libbluray_from_source"]
            receipt["builder_files"]["windows_current_producers.py"]=digest(F.with_name("windows_current_producers.py"))
            receipt["rebuilt"].remove("libplacebo")
            receipt["reused"].remove("FFmpeg development libraries");receipt["reused"].remove("libbluray runtime ABI")
            receipt["reused"].append("Verified current-source FFmpeg/libbluray/libplacebo products (no old V8)")
            views=[]; receipt["current_job_pkgconfig"]={}
            # On imported metadata retain the original verified byte copy,
            # but select a separate explicit current-job pkg-config view.
            for kind,new in (("ffmpeg",ff),("libbluray",bd),("libplacebo",lp)):
                view=job/"pkgconfig"/kind
                receipt["current_job_pkgconfig"][kind]=pkgconfig_view(Path(reuse_current)/"prefix"/kind,new,view);views.append(view)
            bins=[ff/"bin",bd/"bin",lp/"bin",*bins]
            env["PATH"]=os.pathsep.join(map(str,(ff/"bin",bd/"bin",lp/"bin")))+os.pathsep+env["PATH"]
            env["PKG_CONFIG_PATH"]=os.pathsep.join(map(str,(cb/"lib/pkgconfig",*views,lua/"lib/pkgconfig",up/"lib/pkgconfig")))
            env["PKG_CONFIG_LIBDIR"]=env["PKG_CONFIG_PATH"]
            for name,expected in (("libavcodec",ff),("libavformat",ff),("libavutil",ff),("libswscale",ff),("libswresample",ff),("libbluray",bd),("libplacebo",lp)):
                found=Path(sp.check_output([pc,"--variable=prefix",name],env=env,text=True).strip()).resolve()
                if found!=expected:raise ValueError("Imported source package points outside current job: "+name)
        else:
            if increment:
                fresh,lp_receipt=build_lp(inc/"libplacebo",paths["libplacebo"],native,options,identity,meson,ninja,env,run,log,a.jobs,a.reconfigure)
                receipt["incremental_producers"]["libplacebo"]=lp_receipt
                if not lp_receipt["setup_required"]:receipt["rebuilt"].remove("libplacebo")
            else:
                fresh=prefix/"libplacebo"; lpb=job/"libplacebo"
                go(meson,"setup",lpb,paths["libplacebo"],"--native-file",native,f"--prefix={fresh}",*options)
                go(ninja,"-C",lpb,"-j",a.jobs,"install")
            lp=fresh;bins.insert(0,lp/"bin");env["PATH"]=str(lp/"bin")+os.pathsep+env["PATH"]
            env["PKG_CONFIG_PATH"]=str(lp/"lib/pkgconfig")+os.pathsep+env["PKG_CONFIG_PATH"];env["PKG_CONFIG_LIBDIR"]=env["PKG_CONFIG_PATH"]
            if a.source_ffmpeg:
                from windows_bluray import build_bluray
                bd=prefix/"libbluray"
                if increment:
                    bd,receipt["libbluray_from_source"],bd_receipt=build_bd(inc/"libbluray",paths["libbluray"],native,identity,meson,ninja,env,run,log,a.jobs,a.reconfigure)
                    receipt["incremental_producers"]["libbluray"]=bd_receipt
                else:
                    receipt["libbluray_from_source"]=build_bluray(paths["libbluray"],job/"libbluray",bd,native,meson,ninja,env,log,a.jobs,run)
                bins.insert(0,bd/"bin");env["PATH"]=str(bd/"bin")+os.pathsep+env["PATH"]
                env["PKG_CONFIG_PATH"]=str(bd/"lib/pkgconfig")+os.pathsep+env["PKG_CONFIG_PATH"];env["PKG_CONFIG_LIBDIR"]=env["PKG_CONFIG_PATH"]
                resolved=Path(sp.check_output([pc,"--variable=pcfiledir","libbluray"],env=env,text=True).strip()).resolve()
                if resolved!=(bd/"lib/pkgconfig").resolve():raise ValueError("pkgconf did not select source-built Blu-ray")
                receipt["reused"].remove("libbluray runtime ABI")
                if not increment or not bd_receipt["reused"]:receipt["rebuilt"].insert(1,"libbluray+libudfread")
                bash=regular(Path(a.msys_root).resolve()/"usr/bin/bash.exe")
                make=up.parent/"msys-tools/usr/bin/make.exe"
                if not make.is_file():make=regular(bash.with_name("make.exe"))
                nasm=tool("nasm.exe"); ff=prefix/"ffmpeg"; ffb=job/"ffmpeg"
                child=env.copy();child["MSYSTEM"]="UCRT64";child["CHERE_INVOKING"]="1"
                if increment:
                    ff,ff_receipt=build_ff(inc/"ffmpeg",paths["ffmpeg"],identity,roots,files,bash,F.with_name("windows_ffmpeg.sh"),up,lp,gcc,make,nasm,a.jobs,bd,cache_exe,child,run,log,{"ffmpeg":heads["ffmpeg"]},a.reconfigure)
                    receipt["incremental_producers"]["ffmpeg"]=ff_receipt
                else:
                    ffb.mkdir()
                    run([bash,"--noprofile","--norc",F.with_name("windows_ffmpeg.sh").as_posix(),paths["ffmpeg"],ff,up,lp,gcc.parent,make,nasm.parent,a.jobs,bd,*( [cache_exe] if cache_exe else [] )],child,log,ffb)
                bins.insert(0,ff/"bin");env["PATH"]=str(ff/"bin")+os.pathsep+env["PATH"]
                env["PKG_CONFIG_PATH"]=str(ff/"lib/pkgconfig")+os.pathsep+env["PKG_CONFIG_PATH"];env["PKG_CONFIG_LIBDIR"]=env["PKG_CONFIG_PATH"]
                receipt["reused"].remove("FFmpeg development libraries")
                if not increment or not ff_receipt["configure_hit"]:receipt["rebuilt"].insert(1,"ffmpeg")
                receipt["ffmpeg_from_source"]={"revision":heads["ffmpeg"],"configure_script_sha256":digest(F.with_name("windows_ffmpeg.sh")),"compiler_sha256":digest(gcc),"make_sha256":digest(make),"nasm_sha256":digest(nasm)}
        shader_args=[]
        if getattr(a,"incremental",False):
            if not (paths["hdr210-gpu"]/"tools/spirv_cache.py").is_file():raise ValueError("selected HDR210 source has no verified shader cache")
            shader_cache=inside(out,"cache/spirv")
            shader_args=[f"-DHDR210_SPIRV_CACHE_DIR={shader_cache}",f"-DHDR210_SPIRV_JOBS={min(a.jobs,2)}"]
            receipt["shader_cache"]={"path":str(shader_cache),"jobs":min(a.jobs,2),"source":heads["hdr210-gpu"]}
        if increment:
            from windows_incremental_producers import import_prefix
            receipt["incremental_post_identity_sha256"]=verify_snapshot(deps,identity,roots,files,snapshot_env)
            # Preserve producer provenance and copy the verified byte-identical
            # SDKs into this job before assembling the published QA SDK.
            saved={}
            for kind,location,proof,source in (
                ("libplacebo",lp,lp_receipt,None),("libbluray",bd,bd_receipt,None),
                ("ffmpeg",ff,ff_receipt,paths["ffmpeg"])):
                dest=prefix/kind
                saved[kind]=import_prefix(location,dest,proof,kind,source)
            receipt["incremental_imports"]=saved
            finish_transaction(receipt["incremental_producers"])
            from windows_cohort import pkgconfig_view
            views=[]; receipt["current_job_pkgconfig"]={}
            prior_bins={str(p/"bin") for p in (lp,bd,ff)}
            for old,new in ((ff,prefix/"ffmpeg"),(bd,prefix/"libbluray"),(lp,prefix/"libplacebo")):
                bins=[new/"bin" if b==old/"bin" else b for b in bins]
                view=job/"pkgconfig"/new.name
                receipt["current_job_pkgconfig"][new.name]=pkgconfig_view(old,new,view);views.append(view)
            lp,bd,ff=prefix/"libplacebo",prefix/"libbluray",prefix/"ffmpeg"
            env["TMP"]=env["TEMP"]=str(job/"tmp")
            env["PATH"]=os.pathsep.join(map(str,(hdr/"bin",ff/"bin",bd/"bin",lp/"bin")))+os.pathsep+os.pathsep.join(p for p in env["PATH"].split(os.pathsep) if p not in prior_bins)
            env["PKG_CONFIG_PATH"]=os.pathsep.join(map(str,(cb/"lib/pkgconfig",*views,lua/"lib/pkgconfig",up/"lib/pkgconfig")))
            env["PKG_CONFIG_LIBDIR"]=env["PKG_CONFIG_PATH"]
            for name,expected in (("libavcodec",ff),("libavformat",ff),("libavutil",ff),("libswscale",ff),("libswresample",ff),("libbluray",bd),("libplacebo",lp)):
                found=Path(sp.check_output([pc,"--variable=prefix",name],env=env,text=True).strip()).resolve()
                if found!=expected:raise ValueError("Relocated pkg-config points outside the job: "+name)
        cm("hdr210",paths["hdr210-gpu"],hdr,*shader_args,f"-DPython3_EXECUTABLE={sys.executable}",f"-DLIBPLACEBO_SDK={lp}",
           "-DHDR210_ENABLE_D3D11=ON","-DHDR210_ENABLE_VULKAN=ON",f"-DHDR210_DXC_EXECUTABLE={regular(deps/'dxc/bin/x64/dxc.exe')}",
           f"-DHDR210_SPIRV_VAL_EXECUTABLE={regular(up/'bin/spirv-val.exe')}",f"-DHDR210_SPIRV_DIS_EXECUTABLE={regular(up/'bin/spirv-dis.exe')}",
           f"-DHDR210_VULKAN_INCLUDE_DIR={paths['libplacebo']/'3rdparty/Vulkan-Headers/include'}","-DBUILD_TESTING=ON")
        go(tools["ctest.exe"],"--test-dir",job/"hdr210","--output-on-failure","-R","sdk_exports|embedded_assets|validate_spirv")
        cm("cb1",paths["cb1"]/"adapters/windows-sdr",cb,"-DCB1_D3D11_TESTS=ON")
        from windows_cohort import mpv_configuration, capture_prefixes, verify_audio, AUDIO
        mp=job/"mpv"
        extra_mpv, mpv_outputs=mpv_configuration(paths["mpv"])
        go(meson,"setup",mp,paths["mpv"],*extra_mpv,"--native-file",native,"--wrap-mode=nodownload","--buildtype=release","-Dbackend_max_links=1","-Dgpl=true","-Dlibmpv=true","-Dcplayer=true","-Ddefault_library=shared","-Dtests=true","-Dlua=lua52","-Dd3d11=enabled","-Dd3d-hwaccel=enabled","-Dvulkan=enabled","-Dgl=enabled","-Dhdr210=enabled",f"-Dhdr210-sdk={hdr}","-Dcb1-adapter=disabled","-Dcb1-native-stack=enabled","-Dcb1-d3d11-adapter=enabled","-Dmanpage-build=disabled","-Dhtml-build=disabled","-Dpdf-build=disabled")
        go(ninja,"-C",mp,"-j",a.jobs,*mpv_outputs)
        stage=job/"stage";stage.mkdir()
        import collections
        scan=collections.deque()
        for name in mpv_outputs:
            shutil.copy2(mp/name,stage/name); scan.append(stage/name)
        system=Path(os.environ["SystemRoot"])/"System32"
        while scan:
            exe=scan.popleft()
            trace=sp.check_output([gcc.with_name("objdump.exe"),"-p",exe],text=True,errors="replace")
            for dll in re.findall(r"^\s*DLL Name: (.+)$",trace,re.M|re.I):
                dll=dll.strip()
                if Path(dll).name!=dll:raise ValueError(f"invalid PE import: {dll}")
                dest=stage/dll
                if dest.exists():continue
                candidate=next((p/dll for p in bins if (p/dll).is_file()),None)
                if candidate: shutil.copy2(candidate,dest);scan.append(dest)
                elif not (system/dll).exists() and not dll.lower().startswith(("api-ms-win-","ext-ms-win-")):raise ValueError(f"unresolved DLL: {dll}")
        # Equal ABI alone is insufficient: for producers built in this run,
        # verify the DLL bytes in the runnable stage came from its own job.
        products={"libmpv-2.dll":mp/"libmpv-2.dll","libplacebo-420.dll":lp/"bin/libplacebo-420.dll","libmadvr.dll":hdr/"bin/libmadvr.dll"}
        if AUDIO in mpv_outputs:
            verify_audio(stage,mp/AUDIO); products[AUDIO]=mp/AUDIO
        if a.source_ffmpeg:
            receipt["source_prefixes"]=capture_prefixes(job,ffmpeg=ff,libplacebo=lp,libbluray=bd,cb1=cb,mpv=mp,**{"hdr210-gpu":hdr})
            receipt["builder_files"]["windows_cohort.py"]=digest(F.with_name("windows_cohort.py"))
            products["libbluray-4.dll"]=bd/"bin/libbluray-4.dll"
            imported=sp.check_output([gcc.with_name("objdump.exe"),"-p",ff/"bin/avformat-63.dll"],text=True,errors="replace")
            if not re.search(r"(?im)^\s*DLL Name: libbluray-4\.dll\s*$",imported):raise ValueError("FFmpeg not linked with Blu-ray")
            for dll in (ff/"bin").glob("*.dll"):
                if (stage/dll.name).exists():products[dll.name]=dll
            if not {"avcodec-63.dll","avutil-61.dll","avformat-63.dll"}<=set(products):raise ValueError("incomplete source FFmpeg stage")
        for name,p in products.items():
            if digest(p)!=digest(stage/name):raise ValueError(f"wrong staged producer: {name}")
        if cache_exe:run([cache_exe,"--show-stats"],env,log)
        receipt["source_products"]={k:digest(v) for k,v in products.items()}
        clean=env.copy();clean["PATH"]=str(system)+os.pathsep+os.environ["SystemRoot"]
        run([stage/"mpv.com","--no-config","--version"],clean,log,stage)
        run([stage/"mpv.com","--no-config","--no-terminal","--vo=null","--ao=null","--frames=3","av://lavfi:testsrc2=size=160x90:rate=24"],clean,log,stage)
        run([sys.executable,"-B",paths["yuplayer"]/"scripts/windows/verify_dv_runtime_abi.py",stage],clean,log,stage)
        if a.source_ffmpeg:
            run([sys.executable,"-B",F.with_name("windows_bluray.py"),"--verify-stage",stage],clean,log,stage)
            from windows_native_sdk import create_sdk
            sdk_products={**products,"mpv.exe":mp/"mpv.exe","mpv.com":mp/"mpv.com"}
            sdk=create_sdk(job=job,src=paths,gcc=gcc,bins=bins,heads=heads,stage=stage,
                           ffprobe=ff/"bin/ffprobe.exe",products=sdk_products)
            receipt["native_sdk"]={"manifest_sha256":sdk["manifest_sha256"],"path":"sdk","publishable":False}
            codec_env=env.copy();codec_env["PATH"]=str(stage)+os.pathsep+clean["PATH"]
            run([sys.executable,"-B",F.with_name("test_windows_bluray.py"),"--fixture",job/"bdmv-fixture",ff/"bin/ffmpeg.exe"],codec_env,log)
            # The test fixture writer only generates the files. Prove the full
            # BLURAY demux to decoder path again using this job's staged mpv.
            run([stage/"mpv.com","--no-config","--vo=null","--ao=null","--frames=24",
                 "bd://0","--bluray-device="+str(job/"bdmv-fixture")],clean,log,stage)
        if increment and tracked_source_fingerprints(paths)!=request["source_tree_fingerprints"]:raise ValueError("Source bytes changed during native build")
        receipt.update(state="passed",tests=["version (isolated PATH)","3-frame synthetic decode/null outputs","actual DV ABI/provider check and mpv_create"],artifacts={str(p.relative_to(job)):digest(p) for p in stage.iterdir()})
        attest_selected(paths,heads)
        save(job/"receipt.json",receipt);save(out/"latest.json",{"id":runid})
        print("Native runtime:",stage/"mpv.com")
    except BaseException as ex:
        receipt.update(state="failed",error=str(ex));save(job/"receipt.json",receipt);raise
def appbuild(root,out,a,heads,paths):
    """Compile fresh app in isolation using its own CMake pin; do not rebrand an SDK."""
    src=paths["yuplayer"]; runid=datetime.datetime.now().strftime("%Y%m%d-%H%M%S")+"-"+uuid.uuid4().hex[:6]
    from windows_short_app import allocate
    job,app_pointer=allocate(root,out,runid)
    log=job/"build.log"; checkout=job/"src"; env=os.environ.copy()
    archive=regular(Path(a.sdk_archive).resolve()) if a.sdk_archive else None
    lockfile=regular(Path(a.sdk_lock).resolve()) if a.sdk_lock else None
    if lockfile and not archive:raise ValueError("--sdk-lock needs --sdk-archive")
    # Flutter invokes CMake's MSBuild target itself. Keep that invocation
    # single-job and run the Dart AOT only after native/helper link jobs finish.
    env["CMAKE_BUILD_PARALLEL_LEVEL"]="1"
    for key in ("FLYNARWHAL_LOCAL_LIBMPV_SDK","FLYNARWHAL_LOCAL_LIBMPV_ARCHIVE","FLYNARWHAL_V8_COMPILE_ONLY_LOCK","FLYNARWHAL_NATIVE_QA_SDK","FLYNARWHAL_NATIVE_QA_MANIFEST_SHA256"):
        env.pop(key,None)
    env.update(PUB_CACHE=str(Path(a.pub_cache).resolve(strict=True)),FLUTTER_SUPPRESS_ANALYTICS="true",DART_SUPPRESS_ANALYTICS="true")
    receipt={"schema":2,**app_pointer,"state":"building","sources":heads,"physical_output_tested":False,"all_components_rebuilt":False}
    if archive:
        if a.native:raise ValueError("native builds cannot take an SDK archive or overlay historical DLLs")
        archive_sha=digest(archive)
        if lockfile is None and archive_sha!=(src/"third_party/hdr210_patches/windows-sdk-archive.sha256").read_text().strip():
            raise ValueError("SDK archive does not match application pin")
        env["FLYNARWHAL_LOCAL_LIBMPV_ARCHIVE"]=str(archive)
        if lockfile:env["FLYNARWHAL_V8_COMPILE_ONLY_LOCK"]=str(lockfile)
        mode="pinned-reused";receipt.update(archive_sha256=archive_sha,compile_only_lock_sha256=digest(lockfile) if lockfile else None)
    else:
        n=verified(out,heads)
        manifest_sha=json.loads((n/"receipt.json").read_text())["native_sdk"]["manifest_sha256"]
        env.update(FLYNARWHAL_NATIVE_QA_SDK=str(n/"sdk"),FLYNARWHAL_NATIVE_QA_MANIFEST_SHA256=manifest_sha)
        mode="native-sdk-direct";receipt.update(native_id=n.name,native_sdk_sha256=manifest_sha,native_receipt_sha256=digest(n/"receipt.json"))
    save(job/"receipt.json",receipt)
    try:
        run(["git","-c","core.autocrlf=false","clone","--no-hardlinks","--no-checkout","--local",src,checkout],env,log)
        run(["git","-C",checkout,"checkout","--detach",heads["yuplayer"]],env,log)
        if git(checkout,"rev-parse","HEAD")!=heads["yuplayer"]:raise ValueError("application input changed")
        flutter=tool("flutter.bat")
        run([flutter,"pub","get","--offline","--enforce-lockfile"],env,log,checkout)
        run([flutter,"build","windows","--release","--no-pub"],env,log,checkout)
        release=checkout/"build/windows/x64/runner/Release";exe=regular(release/"YUPlayer.exe")
        run([sys.executable,"-B",checkout/"scripts/windows/verify_dv_runtime_abi.py",release],env,log,checkout)
        if mode=="native-sdk-direct":
            run([sys.executable,"-B",checkout/"scripts/windows/verify_native_qa_sdk.py",n/"sdk",manifest_sha,"--bundle",release],env,log,release)
        receipt.update(state="passed",engine=mode,run_path=str(exe),artifacts={p.relative_to(job).as_posix():digest(p) for p in release.rglob("*") if p.is_file()})
        attest_selected(paths,heads)
        save(job/"receipt.json",receipt);save(out/"app-latest.json",app_pointer);print("Application ("+mode+"):",exe)
    except BaseException as e:
        receipt.update(state="failed",error=str(e));save(job/"receipt.json",receipt);raise
def verified(out,heads):
    tag=json.loads((out/"latest.json").read_text())["id"]
    if not re.fullmatch(r"\d{8}-\d{6}-[0-9a-f]{6}",tag):raise ValueError("invalid receipt ID")
    job=inside(out,Path("build")/tag);r=json.loads((job/"receipt.json").read_text())
    if r["state"]!="passed" or heads!=r["sources"] or not r["artifacts"]:raise ValueError("verification baseline changed")
    if {f.relative_to(job).as_posix() for f in (job/"stage").iterdir()}!={Path(n).as_posix() for n in r["artifacts"]}:raise ValueError("stage inventory differs")
    for name,sha in r["artifacts"].items():
        if digest(inside(job,name))!=sha:raise ValueError(f"artifact differs: {name}")
    if r.get("native_sdk"):
        from windows_sdk_contract import verify_sdk
        verify_sdk(job/"sdk",r["native_sdk"]["manifest_sha256"])
    return job
def verify_app(out,heads):
    from windows_short_app import resolve_job
    job=resolve_job(out);r=json.loads((job/"receipt.json").read_text())
    if r.get("state")!="passed" or r["sources"]!=heads:raise ValueError("app baseline differs")
    release=inside(job,"app-native" if r["engine"]=="current-source-native-dev" else "src/build/windows/x64/runner/Release")
    expected=r["artifacts"];files=[p for p in release.rglob("*") if p.is_file()]
    current={p.relative_to(job).as_posix() for p in files}
    if not current or current!=set(expected):raise ValueError("unexpected desktop runtime inventory")
    if any(re.search(r"(?i)(InstallHelper|ProtectedHelper|RecoveryHost|updater).*\.exe$",p.name) for p in files):
        raise ValueError("update helper present in developer runtime")
    for p in files:
        if digest(inside(job,p.relative_to(job)))!=expected[p.relative_to(job).as_posix()]:raise ValueError(f"app file changed: {p.name}")
    for name in ("YUPlayer.exe","flutter_windows.dll","libmpv-2.dll","media_kit_libs_windows_video_plugin.dll","data/app.so","data/icudtl.dat"):
        if regular(release/name).stat().st_size==0:raise ValueError(f"empty runtime component: {name}")
    with (release/"YUPlayer.exe").open("rb") as stream:
        if stream.read(2)!=b"MZ":raise ValueError("not an executable")
        stream.seek(60);offset=struct.unpack("<I",stream.read(4))[0];stream.seek(offset)
        if stream.read(6)!=b"PE\0\0\x64\x86":raise ValueError("runner is not x64")
    clean=os.environ.copy();clean["PATH"]=str(Path(os.environ["SystemRoot"])/"System32")
    sp.run([sys.executable,"-B",job/"src/scripts/windows/verify_dv_runtime_abi.py",release],env=clean,cwd=release,check=True)
    if r["engine"]=="native-sdk-direct":
        if not re.fullmatch(r"\d{8}-\d{6}-[a-f0-9]{6}",r["native_id"]):raise ValueError("invalid native source ID")
        native=inside(out,Path("build")/r["native_id"]); nr=native/"receipt.json"
        if digest(nr)!=r["native_receipt_sha256"]:raise ValueError("native source receipt changed")
        sp.run([sys.executable,"-B",job/"src/scripts/windows/verify_native_qa_sdk.py",native/"sdk",r["native_sdk_sha256"],"--bundle",release],env=clean,check=True)
    print("Verified x64 manual-update developer runtime:",release/"YUPlayer.exe")

def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root",type=Path,default=next((p for p in F.parents if (p/"init_workspace.py").is_file()),None))
    import windows_tasks as tasks
    sub=parser.add_subparsers(dest="cmd",required=True)
    tasks.add_parser(sub)
    for name in ("plan","build","verify","app","verify-app","helpers","qa-cycle","deps-import","deps-verify"):
        s=sub.add_parser(name);s.add_argument("--profile",choices=["qa","full"],default="qa")
        if not name.startswith("deps-"):s.add_argument("--task")
        if name in ("deps-import","deps-verify"):
            s.add_argument("--deps-root",type=Path)
            if name=="deps-import":s.add_argument("--from-deps",type=Path,required=True)
        if name in ("helpers","qa-cycle"):
            s.add_argument("--nvapi-sdk",type=Path,required=True);s.add_argument("--fel-fixture",type=Path)
        if name=="qa-cycle":
            s.add_argument("--fixture-root",type=Path,required=True);s.add_argument("--basic",action="store_true",help="basic local playback/identity only; defer full baseline")
        if name in ("app","qa-cycle"):
            s.add_argument("--native",action="store_true",help="compile and link against the current verified native job SDK (default without an archive)");s.add_argument("--sdk-archive");s.add_argument("--sdk-lock");s.add_argument("--pub-cache",required=True)
        if name in ("build","qa-cycle"):
            s.add_argument("--reuse-current-producers",type=Path,help="verified passing current source job, never historical V8 SDK");s.add_argument("--current-producer-receipt-sha256")
            s.add_argument("--incremental",action="store_true",help="verified task-local persistent producer builds");s.add_argument("--reconfigure",action="store_true",help="create fresh incremental producer generations");s.add_argument("--source-ffmpeg",action=argparse.BooleanOptionalAction,default=True,help="compile FFmpeg and the pinned Blu-ray/UDF provider from source (default); --no-source-ffmpeg is compatibility-only");s.add_argument("--msys-root",default="C:/msys64");s.add_argument("--ccache",metavar="CCACHE.EXE",help="optional content-checked compiler cache, private per task/profile");s.add_argument("--deps-root",help="verified relocatable toolchain (default deps/toolchains/windows-x64)");s.add_argument("--reuse-root",help="explicit historical dependency prefix; not independent QA");s.add_argument("--gcc",default="C:/msys64/ucrt64/bin/gcc.exe");s.add_argument("--jobs",type=int,default=0)
    a=parser.parse_args()
    if not a.root:parser.error("pass --root <workspace> before the subcommand")
    root=a.root.resolve(strict=True);out=inside(root,"out/windows-x64/qa")
    init=bootstrap(root)
    with init.workspace_lock(root):
        if a.cmd in {"deps-import","deps-verify"}:
            import windows_dependencies as dep
            dest=(a.deps_root or root/"deps/toolchains/windows-x64").absolute()
            if a.cmd=="deps-import":dep.provision(a.from_deps,dest)
            else:print(json.dumps({**dep.verify(dest),"pkgconf":dep.prefix_probe(dest)},indent=2))
            return
        heads=state(root)
        issues=init.verify_locks(root)
        if issues:raise ValueError("; ".join(issues))
        if a.cmd=="task":tasks.dispatch(root,a,heads);return
        paths,heads,out=tasks.select(root,heads,a.task,a.profile)
        if F.parent!=paths["mpv-winbuild"]:raise ValueError("use the build.py in this task's selected mpv-winbuild worktree")
        attest_selected(paths,heads)
        if a.cmd=="plan":print(json.dumps({"sources":heads,"platform":"windows-x64","native":["libplacebo","libbluray+libudfread","ffmpeg","hdr210-gpu","cb1","mpv","QA SDK"],"external":["provisioned toolchain and external codec libraries"],"source_paths":{k:str(v) for k,v in paths.items()}},indent=2));return
        if a.cmd=="qa-cycle":
            if not a.fel_fixture:raise ValueError("qa-cycle requires the explicit verified --fel-fixture")
            from windows_qa_cohort import workflow
            workflow(root,out,a,heads,paths);return
        if a.cmd=="helpers":
            from windows_p3_helpers import execute
            native=verified(out,heads)
            spot=inside(out,Path("helpers")/(native.name+"-"+uuid.uuid4().hex[:12]))
            execute(native,paths,a.nvapi_sdk,spot,a.fel_fixture);attest_selected(paths,heads); print("Offscreen-only same-job helper receipt:",spot/"receipt.json"); return
        if a.cmd=="verify-app":verify_app(out,heads);return
        if a.cmd=="app":appbuild(root,out,a,heads,paths);return
        if a.cmd=="build":
            a.jobs=tasks.job_budget(a.jobs)
            build(root,out,a,heads,paths);return
        job=verified(out,heads); print("Verified native QA runtime:",job/"stage/mpv.com")
