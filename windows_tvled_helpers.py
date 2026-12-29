"""Source-only P1 Windows TV-led contract build (no release or display authority).

The older P1 publish script is a local-signed historical experiment, not a
reproducible SDK builder. This command deliberately never emits a candidate
EXE or signs/dispatches a real HDMI role until that contract is migrated.
"""
import argparse
import hashlib
import json
import os
import re
from pathlib import Path
import subprocess
import sys

# These translation units have only CPU/mock tests. Keep this list explicit.
CONTRACTS = {
    "p1-supervisor-test": (["--self-test"], ["bcrypt.lib"]),
    "p1-trial-reply-pump-test": ([], []),
    "p1-entry-gate-test": ([], ["bcrypt.lib"]),
    "p1-owner-release-test": ([], []),
    "p1-owner-lifetime-test": (["--offscreen-lifecycle"], []),
    "p1-control-test": ([], ["user32.lib"]),
}

def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def file(path):
    p = Path(path)
    if not p.is_file():
        raise ValueError("required source/tool missing: " + str(p))
    return p.resolve(strict=True)


def vs_tools(pin):
    pf = Path(os.environ["ProgramFiles(x86)"])
    vswhere = file(pf/"Microsoft Visual Studio/Installer/vswhere.exe")
    install = subprocess.check_output(
        [str(vswhere), "-latest", "-products", "*", "-requires",
         "Microsoft.VisualStudio.Component.VC.Tools.x86.x64",
         "-property", "installationPath"], text=True).strip()
    if not install or "\n" in install:
        raise ValueError("MSVC x64 installation not uniquely resolved")
    vc = Path(install)/"VC/Tools/MSVC"/pin["msvc"]
    kit = pf/"Windows Kits/10"
    v = pin["windowsSdk"]
    if pin["arch"] != "x64":
        raise ValueError("P1 compiler must target x64")
    bindir = vc/"bin/Hostx64/x64"
    cl = file(bindir/"cl.exe")
    tools = {"cl":cl,"link":file(bindir/"link.exe"),
             "lib":file(bindir/"lib.exe"),"fxc":file(kit/"bin"/v/"x64/fxc.exe")}
    env = os.environ.copy()
    dirs = [bindir,kit/"bin"/v/"x64",Path(env["SYSTEMROOT"])/"System32",Path(env["SYSTEMROOT"])]
    env.update(PATH=os.pathsep.join(map(str,dirs)),
      INCLUDE=os.pathsep.join(map(str,[vc/"include"]+[kit/"Include"/v/n for n in ("ucrt","um","shared","winrt")])),
      LIB=os.pathsep.join(map(str,[vc/"lib/x64",kit/"Lib"/v/"um/x64",kit/"Lib"/v/"ucrt/x64"])))
    for var in ("CL","_CL_","LINK","_LINK_","LIBPATH"):
        env.pop(var,None)
    return tools, env


def verified_native_stage(job, receipt):
    stage=job/"stage"
    def redirected(p):
        return p.is_symlink() or bool(getattr(p.lstat(),"st_file_attributes",0)&0x400)
    if redirected(stage): raise ValueError("redirected native stage")
    expected=receipt.get("artifacts",{})
    files=list(stage.iterdir())
    if not files or any(not p.is_file() or redirected(p) for p in files):
        raise ValueError("invalid native stage inventory")
    actual={p.relative_to(job).as_posix():digest(p) for p in files}
    normalized={Path(k).as_posix():v for k,v in expected.items()}
    if actual!=normalized:
        raise ValueError("native stage inventory/hash mismatch")
    return stage


def source_paths(builder,mpv):
    qa = builder/"hdr210/dv-qa"
    vendor = mpv/"third_party/kodi-tvled"
    p1 = qa/"tvled-v9"
    return qa,vendor,p1


def compile_contracts(builder, mpv, job):
    """Compile six disarmed tests against selected sources; never open media/HDMI."""
    builder,mpv,job=map(lambda p:Path(p).resolve(),(builder,mpv,job))
    qa,vendor,p1=source_paths(builder,mpv)
    pinfile=file(p1/"stream15-build-lock.json")
    pin=json.loads(pinfile.read_text(encoding="utf-8"))["toolchain"]
    tools, env=vs_tools(pin)
    job.mkdir(parents=True,exist_ok=False)
    env.update(TEMP=str(job),TMP=str(job))
    log=job/"contracts.log"
    def run(args, expect=0):
        with log.open("a",encoding="utf-8") as stream:
            stream.write("\n> "+subprocess.list2cmdline(list(map(str,args)))+"\n")
        child = subprocess.run(list(map(str,args)),cwd=job,env=env,
                stdout=subprocess.PIPE,stderr=subprocess.STDOUT,timeout=300)
        with log.open("ab") as stream:
            stream.write(child.stdout)
        if child.returncode!=expect:
            raise RuntimeError(f"TV-led mock command returned {child.returncode}, expected {expect}: {args[0]}; see {log}")
    # Original upstream source identity verification; no external Kodi root.
    run([sys.executable,"-B",file(qa/"v9-freeze-reference.py"),vendor])
    results = {}
    for name,(args,libs) in CONTRACTS.items():
        source=file(p1/(name+".cpp"))
        exe=job/(name+".exe")
        run([tools["cl"],"/nologo","/std:c++20","/EHsc","/utf-8","/W4","/WX","/O2","/MD",
             "/D_WIN32_WINNT=0x0A00",source,"/Fo:"+str(job/(name+".obj")),
             "/Fe:"+str(exe),"/link","/Brepro",*libs])
        run([exe,*args])
        if name=="p1-supervisor-test":
            run([exe,"--one-shot-profile"],expect=64)
        results[name]={"source_sha256":digest(source),"binary_sha256":digest(exe),
                       "test_exit":0}
    data={"schema":1,"mode":"tvled-contracts-only","physical_output_tested":False,
          "helper_release_eligible":False,"tools":{n:digest(p) for n,p in tools.items()},
          "vendor_manifest_sha256":digest(vendor/"VENDOR-MANIFEST.json"),
          "toolchain_lock_sha256":digest(pinfile),"results":results,
          "log_sha256":digest(log)}
    (job/"contracts-receipt.json").write_text(json.dumps(data,indent=2)+"\n",encoding="utf-8")
    return data



def compile_video_offscreen(builder, mpv, cb1, native_job, job):
    """Compile the original isolated P1 video/GPU test, from fresh sources.
    No playback is run: only the no-argument fail-closed path is checked."""
    builder,mpv,cb1,native_job,job=map(lambda p:Path(p).resolve(),(builder,mpv,cb1,native_job,job))
    qa,vendor,p1=source_paths(builder,mpv)
    tools,env=vs_tools(json.loads(file(p1/"stream15-build-lock.json").read_text(encoding="utf-8"))["toolchain"])
    tools["dumpbin"]=file(tools["cl"].with_name("dumpbin.exe"))
    receipt=json.loads(file(native_job/"receipt.json").read_text(encoding="utf-8"))
    ff=native_job/"prefix/ffmpeg"
    names=("avcodec-63","avformat-63","avutil-61")
    if receipt["state"]!="passed" or "ffmpeg" not in receipt["rebuilt"]:
        raise ValueError("requires successful source-built FFmpeg native job")
    stage=verified_native_stage(native_job,receipt)
    for name in names:
        dll=name+".dll"
        if digest(file(ff/"bin"/dll))!=receipt["source_products"].get(dll) or digest(file(ff/"bin"/dll))!=digest(file(stage/dll)):
            raise ValueError("mismatched native FFmpeg producer: "+dll)
    job.mkdir(parents=True,exist_ok=False)
    env.update(TEMP=str(job),TMP=str(job))
    env["PATH"]=str(stage)+os.pathsep+env["PATH"]
    log=job/"video-contract.log"
    def run(args, expect=0):
        args=list(map(str,args))
        child=subprocess.run(args,cwd=job,env=env,stdout=subprocess.PIPE,stderr=subprocess.STDOUT,timeout=300)
        with log.open("ab") as stream:
            stream.write(("\n> "+subprocess.list2cmdline(args)+"\n").encode())
            stream.write(child.stdout)
        if child.returncode!=expect:
            raise RuntimeError(f"TV-led video command returned {child.returncode}, expected {expect}: {args[0]}; see {log}")
        return child.stdout.decode(errors="replace")
    run([sys.executable,"-B",file(qa/"v9-freeze-reference.py"),vendor])
    for name in names:
        exports=run([tools["dumpbin"],"/nologo","/exports",stage/(name+".dll")])
        symbols=re.findall(r"^\s*\d+\s+[0-9A-Fa-f]+\s+[0-9A-Fa-f]+\s+(av\w+)\s*$",exports,re.M)
        if not symbols or len(set(symbols))!=len(symbols):raise ValueError("invalid exports: "+name)
        defs=job/(name+".def")
        defs.write_text("LIBRARY "+name+".dll\nEXPORTS\n"+"\n".join(symbols)+"\n",encoding="ascii")
        run([tools["lib"],"/nologo","/machine:x64","/def:"+str(defs),"/out:"+str(job/(name+".lib"))])
    upstream=vendor/"upstream"
    dolby=upstream/"xbmc/cores/VideoPlayer/VideoRenderers/windows/dolby"
    carrier=vendor/"carrier"; test=mpv/"test"
    includes=[job,cb1/"src",test,ff/"include",carrier/"include",carrier/"tests",dolby,upstream/"xbmc/rendering/dx"]
    for name in ("compose_chroma","compose_luma","copy_ps","el_vertical","fullscreen_vs","gui_ps","pack","reshape","scale","unpack_p010"):
        profile=name[-2:] if name.endswith(("_ps","_vs")) else "cs"
        run([tools["fxc"],"/nologo","/Fh",job/("dovi_"+name+".h"),"/E","main","/T",profile+"_5_0","/O3",
             *(["/Gis"] if name=="compose_chroma" else []),"/Vn","dovi_"+name,"/Qstrip_reflect",
             file(upstream/"system/shaders"/("dovi_"+name+".hlsl"))])
    common=["/nologo","/utf-8","/O2","/Gy","/MD","/D_WIN32_WINNT=0x0A00",*["/I"+str(d) for d in includes]]
    sources=[dolby/n for n in ("DvGpuCarrier.cpp","DvRpuTransport.cpp","DvMappingTables.cpp")]
    sources += [carrier/"src"/n for n in ("prepared.cpp","renderer.cpp","carrier.cpp","packet.cpp")]
    sources += [test/"windows-tvled-p1-video-session.c",test/"windows-tvled-p1-video-qa.cpp"]
    objs=[]
    for source in sources:
        obj=job/(source.stem+".obj")
        flags=["/std:c11"] if source.suffix==".c" else ["/std:c++20","/EHsc","/DNOMINMAX"]
        run([tools["cl"],*common,*flags,"/c","/Fo:"+str(obj),file(source)])
        objs.append(obj)
    exe=job/"p1-video-offscreen.exe"
    run([tools["link"],"/nologo","/OPT:REF","/Brepro","/out:"+str(exe),*objs,
         *(job/(n+".lib") for n in names),"d3d11.lib","dxgi.lib"])
    run([exe],expect=64)
    data={"schema":1,"mode":"video-offscreen-build-and-refuse-only","physical_output_tested":False,
          "fel_playback_tested":False,"helper_release_eligible":False,
          "native_receipt_sha256":digest(native_job/"receipt.json"),
          "ffmpeg_headers":{p.relative_to(ff).as_posix():digest(p) for p in (ff/"include").rglob("*.h")},
          "sources":{p.name:digest(p) for p in sources},
          "vendor_manifest_sha256":digest(vendor/"VENDOR-MANIFEST.json"),
          "tools":{n:digest(p) for n,p in tools.items()},
          "artifacts":{p.name:digest(p) for p in job.iterdir() if p.is_file()},"refusal_rc":64}
    (job/"video-receipt.json").write_text(json.dumps(data,indent=2)+"\n",encoding="utf-8")
    return data


def verify_nvapi(root):
    root=Path(root).resolve(strict=True)
    manifest=root/"nvapi-sdk-receipt.json"
    if digest(file(manifest))!="ae0922bcb5b4e89767f35a907087649157d6b64098446f88195fc7f348aa40a8":
        raise ValueError("external NVAPI SDK manifest pin differs")
    j=json.loads(manifest.read_text(encoding="utf-8"))
    if j.get("schema")!=1 or j.get("origin")!="https://github.com/NVIDIA/nvapi.git" or j.get("revision")!="51e5aae4bc40c3ccd3fb7d4dfd94256e7bfc496e" or j.get("license")!="MIT" or j.get("arch")!="x64":
        raise ValueError("unexpected external NVAPI SDK revision")
    expected=set(j["files"])
    if not {"nvapi.h","NvApiDriverSettings.h","License.txt","amd64/nvapi64.lib"}<=expected:
        raise ValueError("incomplete NVAPI inventory")
    for name,row in j["files"].items():
        p=root/name
        if p.resolve()!=p or not p.is_relative_to(root) or not p.is_file():
            raise ValueError("redirected NVAPI SDK entry: "+name)
        raw=p.read_bytes()
        blob=hashlib.sha1(b"blob "+str(len(raw)).encode()+b"\0"+raw).hexdigest()
        if len(raw)!=row["bytes"] or hashlib.sha256(raw).hexdigest()!=row["sha256"] or blob!=row["git_blob"]:
            raise ValueError("NVAPI SDK pin mismatch: "+name)
    actual={p.relative_to(root).as_posix() for p in root.rglob("*") if p.is_file()}
    if actual!=expected|{manifest.name}:raise ValueError("unexpected NVAPI SDK file")
    return root,digest(manifest)


def import_names(text):
    return sorted({match.group(1).lower() for match in re.finditer(
        r"^\s+([a-zA-Z0-9_.+-]+\.dll)\s*$",text,re.M|re.I)})


def verify_helper_imports(exes,stage,tools,env):
    # PE imports are a necessary but not sufficient closure proof. Dynamic
    # authenticated NVAPI/native role loads remain governed by runtime checks.
    dumpbin=file(tools["cl"].with_name("dumpbin.exe"))
    sysdir=Path(env["SYSTEMROOT"])/"System32"
    result={}
    for exe in exes:
        raw=subprocess.check_output([str(dumpbin),"/nologo","/dependents",str(exe)],
                                    env=env,cwd=exe.parent,timeout=120)
        names=import_names(raw.decode(errors="replace"))
        if not names:raise ValueError("missing PE imports: "+exe.name)
        deps={}
        for name in names:
            if (exe.parent/name).exists():raise ValueError("helper-local DLL shadows selected stage: "+name)
            p=stage/name
            if p.is_file():deps[name]={"origin":"verified-stage","sha256":digest(p)}
            elif name.startswith(("api-ms-win-","ext-ms-win-")):
                deps[name]={"origin":"Windows API set"}
            elif (sysdir/name).is_file():deps[name]={"origin":"System32"}
            else:raise ValueError("unresolved helper runtime import: "+name)
        result[exe.name]=deps
    return result


def compile_disarmed_hosts(builder,mpv,cb1,native_job,video_job,nvapi,job):
    """Compile status/controller, original Kodi pattern, and full original
    owner audit against the freshly built carrier, with live dispatch OFF."""
    builder,mpv,cb1,native_job,video_job,job=map(lambda p:Path(p).resolve(),(builder,mpv,cb1,native_job,video_job,job))
    nvapi,nvapi_sha=verify_nvapi(nvapi)
    qa,vendor,p1=source_paths(builder,mpv)
    vr=json.loads(file(video_job/"video-receipt.json").read_text(encoding="utf-8"))
    nr=json.loads(file(native_job/"receipt.json").read_text(encoding="utf-8"))
    if vr.get("native_receipt_sha256")!=digest(native_job/"receipt.json") or vr.get("vendor_manifest_sha256")!=digest(vendor/"VENDOR-MANIFEST.json"):
        raise ValueError("video helper source stage does not match this job")
    stage=verified_native_stage(native_job,nr)
    carrier_names=("DvGpuCarrier","DvRpuTransport","DvMappingTables","prepared","renderer","carrier","packet")
    ff_names=("avcodec-63","avformat-63","avutil-61")
    for n in [n+".obj" for n in carrier_names]+[n+".lib" for n in ff_names]:
        if digest(file(video_job/n))!=vr["artifacts"].get(n):
            raise ValueError("carrier artifact differs from this job: "+n)
    tools,env=vs_tools(json.loads(file(p1/"stream15-build-lock.json").read_text(encoding="utf-8"))["toolchain"])
    job.mkdir(parents=True,exist_ok=False)
    env.update(TEMP=str(job),TMP=str(job))
    env["PATH"]=str(stage)+os.pathsep+env["PATH"]
    log=job/"host-build.log"
    def run(args,expect=0):
        args=list(map(str,args))
        child=subprocess.run(args,cwd=job,env=env,stdout=subprocess.PIPE,stderr=subprocess.STDOUT,timeout=300)
        with log.open("ab") as stream:
            stream.write(("\n> "+subprocess.list2cmdline(args)+"\n").encode())
            stream.write(child.stdout)
        if child.returncode!=expect:
            raise RuntimeError(f"TV-led host command returned {child.returncode}, expected {expect}: {args[0]}; see {log}")
    run([sys.executable,"-B",file(qa/"v9-freeze-reference.py"),vendor])
    upstream=vendor/"upstream"; carrier=vendor/"carrier"; h=vendor/"sample-kodi-hdr42212"
    dolby=upstream/"xbmc/cores/VideoPlayer/VideoRenderers/windows/dolby"
    test=mpv/"test"; ff=native_job/"prefix/ffmpeg"
    run([sys.executable,"-I",file(p1/"adapt.py"),h])
    run([sys.executable,"-I",file(h/"generate-hdr-host.py"),upstream,"offline.hpp","offline-entry.inc","exact.inc"])
    run([sys.executable,"-I",file(p1/"adapt-realowner.py"),h])
    run([sys.executable,"-I",file(h/"generate-hdr-host.py"),upstream,file(h/"host-rate.hpp"),"realowner-entry.inc","realowner-exact.inc"])
    run([sys.executable,"-I",file(h/"generate-hdr-host.py"),upstream,file(h/"host-rate.hpp"),
         file(h/"hdr-wcg-enhanced-main.cpp"),"kodi-tvled-pattern-disarmed.cpp"])
    common=["/nologo","/utf-8","/O2","/Gy","/MD","/D_WIN32_WINNT=0x0A00",
            "/DNOMINMAX","/DWIN32_LEAN_AND_MEAN","/DHAVE_NVAPI=1","/DKODI_EXACT_SAMPLE_LIVE=0",
            "/DKODI_TEST_RATE_2997=0","/DKODI_TEST_HDR_WCG_EXPECT=-1","/DYU_V9_STREAM15=1"]
    for path in (job,video_job,cb1/"src",test,ff/"include",nvapi,dolby,
                 upstream/"xbmc/rendering/dx",carrier/"include",carrier/"tests"):
        common.append("/I"+str(path))
    def obj(source,name=None):
        source=file(source); out=job/((name or source.stem)+".obj")
        flags=["/std:c11"] if source.suffix.lower()==".c" else ["/std:c++20","/EHsc"]
        run([tools["cl"],*common,*flags,"/c","/Fo:"+str(out),source])
        return out
    controller=obj(p1/"controller.cpp")
    owner=obj(qa/"tvled-v8-p6-owner-session.cpp")
    decoder=obj(test/"windows-tvled-v9-decode.c")
    main=obj(p1/"main.cpp","tvled-v9")
    real=obj(p1/"realowner-compile.cpp")
    pattern=obj(job/"kodi-tvled-pattern-disarmed.cpp")
    carrier_objs=[video_job/(n+".obj") for n in carrier_names]
    system=["d3d11.lib","dxgi.lib","user32.lib","shell32.lib","bcrypt.lib","advapi32.lib"]
    def linked(name,objects,*libs,no_ref=False):
        exe=job/name
        run([tools["link"],"/nologo","/Brepro","/MACHINE:X64","/SUBSYSTEM:CONSOLE",
             "/OPT:NOREF" if no_ref else "/OPT:REF","/out:"+str(exe), *objects,*libs])
        return exe
    ff_libs=[video_job/(n+".lib") for n in ff_names]
    delay=["/DELAYLOAD:"+n+".dll" for n in ff_names]
    code_libs=[*delay,"delayimp.lib",*ff_libs,nvapi/"amd64/nvapi64.lib",*system]
    # All physical entry points in these outputs remain compiled out or
    # unreachable. No release publisher names or signed cohort are created.
    status=linked("yu-tvled-v9-disarmed.exe",[main,controller,owner,decoder,*carrier_objs],*code_libs)
    audit=linked("yu-tvled-v9-original-owner-audit.exe",[real,owner,decoder,*carrier_objs],*code_libs,no_ref=True)
    pat=linked("kodi-tvled-pattern-disarmed.exe",[pattern,*carrier_objs],nvapi/"amd64/nvapi64.lib",*system)
    run([status,"--v9-status-json"])
    run([status],expect=64)
    run([audit,"--v9-realowner-audit-status"])
    run([audit,"--one-shot"],expect=64)
    run([pat,"--self-check"])
    run([pat,"--one-shot"],expect=64)
    imports=verify_helper_imports((status,audit,pat),stage,tools,env)
    result={"schema":1,"mode":"disarmed-hosts","physical_output_tested":False,"helper_release_eligible":False,
            "outputs":{p.name:digest(p) for p in (status,audit,pat)},"pe_imports":imports,
            "native_receipt_sha256":digest(native_job/"receipt.json"),
            "video_receipt_sha256":digest(video_job/"video-receipt.json"),
            "nvapi_sdk_receipt_sha256":nvapi_sha,
            "vendor_manifest_sha256":digest(vendor/"VENDOR-MANIFEST.json"),
            "artifacts":{p.name:digest(p) for p in job.iterdir() if p.is_file()},
            "physical_dispatch_refused":True}
    (job/"host-receipt.json").write_text(json.dumps(result,indent=2)+"\n",encoding="utf-8")
    return result

if __name__=="__main__":
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--builder",type=Path,required=True)
    parser.add_argument("--mpv",type=Path,required=True)
    parser.add_argument("--job",type=Path,required=True)
    parser.add_argument("--native-job",type=Path)
    parser.add_argument("--cb1",type=Path)
    parser.add_argument("--video-job",type=Path)
    parser.add_argument("--nvapi-sdk",type=Path)
    args=parser.parse_args()
    if args.video_job:
        if not (args.cb1 and args.native_job and args.nvapi_sdk): parser.error("--video-job requires --cb1 --native-job --nvapi-sdk")
        print(json.dumps(compile_disarmed_hosts(args.builder,args.mpv,args.cb1,args.native_job,args.video_job,args.nvapi_sdk,args.job),indent=2))
        sys.exit(0)
    if args.native_job:
        if not args.cb1: parser.error("--native-job requires --cb1")
        print(json.dumps(compile_video_offscreen(args.builder,args.mpv,args.cb1,args.native_job,args.job),indent=2))
        sys.exit(0)
    print(json.dumps(compile_contracts(args.builder,args.mpv,args.job),indent=2))
