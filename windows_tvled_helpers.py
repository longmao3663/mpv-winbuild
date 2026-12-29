"""Source-only P1 Windows TV-led contract build (no release or display authority).

The older P1 publish script is a local-signed historical experiment, not a
reproducible SDK builder. This command deliberately never emits a candidate
EXE or signs/dispatches a real HDMI role until that contract is migrated.
"""
import argparse
import hashlib
import json
import os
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
    import re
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

if __name__=="__main__":
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--builder",type=Path,required=True)
    parser.add_argument("--mpv",type=Path,required=True)
    parser.add_argument("--job",type=Path,required=True)
    parser.add_argument("--native-job",type=Path)
    parser.add_argument("--cb1",type=Path)
    args=parser.parse_args()
    if args.native_job:
        if not args.cb1: parser.error("--native-job requires --cb1")
        print(json.dumps(compile_video_offscreen(args.builder,args.mpv,args.cb1,args.native_job,args.job),indent=2))
        sys.exit(0)
    print(json.dumps(compile_contracts(args.builder,args.mpv,args.job),indent=2))
