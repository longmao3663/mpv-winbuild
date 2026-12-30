"""Short, source-verified Windows basic runtime acceptance. No GUI, HDMI or release."""
import argparse
import json
import os
from pathlib import Path
import re
import subprocess as sp
import sys
from windows_sdk_contract import digest, verify_sdk, verify_bundle, clean_entry, require
from windows_bluray import probe_bluray_runtime, LIBBLURAY_VERSION

def verify_bdj_runtime_layout(app_root, version=LIBBLURAY_VERSION):
    """Verify bundled BD-J x64 JRE + paired JAR static layout (P3-01 / REV-033).

    Static inventory passing does NOT establish live BD-J runtime verification.
    """
    res = probe_bluray_runtime(app_root, version=version)
    require(res["static_inventory_verified"],
            f"BD-J static runtime inventory invalid ({res['failure_stage']}): {res['diagnostic']}")
    return {
        "static_inventory_verified": True,
        "bdj_runtime_verified": False,
        "verification_level": res["verification_level"],
        "jar_status": res["jar_status"],
    }

def read(p):
    clean_entry(p)
    return json.loads(p.read_text(encoding="utf8"))

def verify_sources(root, args, heads):
    paths={name:root/"src"/name for name in heads}
    for spec in args:
        name,path=spec.split("=",1)
        require(name in paths, "Unknown source override: "+name)
        paths[name]=Path(path).absolute()
    for name,path in paths.items():
        clean_entry(path)
        cmd=["git","-c","safe.directory="+path.as_posix(),"-C",str(path)]
        head=sp.check_output(cmd+["rev-parse","HEAD"],text=True).strip()
        dirty=sp.check_output(cmd+["status","--porcelain","--untracked-files=normal"],text=True).strip()
        require(head==heads[name] and not dirty,"Wrong or dirty source: "+name)
    return paths

def main():
    p=argparse.ArgumentParser(description=__doc__)
    for name in ("workspace","native-job","fixture-root","output"):
        p.add_argument("--"+name,type=Path,required=True)
    p.add_argument("--repo",action="append",default=[],metavar="NAME=PATH")
    p.add_argument("--app-job",type=Path)
    p.add_argument("--app-validator",type=Path,help="Trusted stricter QA validator for frozen pre-validator app")
    a=p.parse_args()
    if os.name!="nt":p.error("Windows only")
    root=a.workspace.resolve(strict=True);job=a.native_job.resolve(strict=True)
    out=a.output.absolute();require(out.is_relative_to(root/"out"),"Write a fresh acceptance directory under workspace out")
    out.mkdir(parents=True,exist_ok=False)
    report={"schema":1,"kind":"windows-basic-acceptance","physical_hdmi":False,"gui_started":False,
            "full_W_P5":False,"release":False,"results":{}}
    def save():
        (out/"receipt.json").write_text(json.dumps(report,indent=2,sort_keys=True)+"\n",encoding="utf8")
    def run(name,argv,env,cwd=None,timeout=120):
        log=out/(name+".log")
        with log.open("wb") as f:
            f.write((sp.list2cmdline(map(str,argv))+"\n").encode());f.flush()
            proc=sp.run(list(map(str,argv)),env=env,cwd=cwd,stdout=f,stderr=sp.STDOUT,timeout=timeout,
                       creationflags=sp.CREATE_NO_WINDOW)
        require(proc.returncode==0,f"{name} rc={proc.returncode}")
        return log.read_text(encoding="utf8",errors="replace")
    def case(name, fn):
        try:
            report["results"][name]={"state":"passed","detail":fn()}
        except (OSError,ValueError,KeyError,RuntimeError,sp.SubprocessError) as e:
            report["results"][name]={"state":"failed","detail":str(e)}
        save()
        print(name,report["results"][name],flush=True)
    save()
    n=read(job/"receipt.json");require(n["state"]=="passed" and n["profile"]=="qa","Native receipt not passed")
    heads=n["sources"];paths=verify_sources(root,a.repo,heads)
    pin=n["native_sdk"]["manifest_sha256"];sdk=job/"sdk"
    meta=verify_sdk(sdk,pin);require(meta["sources"]==heads,"SDK/native source mismatch")
    stage=job/"stage"
    actual={p.relative_to(job).as_posix():digest(p) for p in stage.iterdir() if p.is_file()}
    expected={Path(name).as_posix():sha for name,sha in n["artifacts"].items()}
    require(actual==expected,"Native staged receipt differs")
    for name,hashes in n["source_products"].items():
        require(meta["source_products"].get(name)==hashes,"Source product mismatch: "+name)
    report.update(sources=heads,native_receipt_sha256=digest(job/"receipt.json"),native_sdk_manifest_sha256=pin)
    save()
    env=os.environ.copy()
    env["PATH"]=str(Path(os.environ["SystemRoot"])/"System32")
    # Builder checker is maintained separately from the frozen build commit;
    # it reads and verifies actual job bytes, never rebuilds or changes them.
    checker=Path(__file__).with_name("hdr210")/"check-dv-windows.py"
    case("native-actual-abi-sdk",lambda:run("native-actual-abi-sdk",[sys.executable,"-B",checker,
                  "--sdk",sdk,"--native-qa","--manifest-sha256",pin],env).strip())
    case("bluray-provider",lambda:run("bluray-provider",[sys.executable,"-B",Path(__file__).with_name("windows_bluray.py"),
                  "--verify-stage",sdk/"bin"],env).strip())
    fixture=a.fixture_root.resolve(strict=True);fm=read(fixture/"fixture-manifest.json")
    require(fm["purpose"]=="Windows local synthetic DV regression only","Not a verified synthetic fixture manifest")
    def fixture_file(name):
        path=fixture/name;clean_entry(path);entry=fm["files"][name]
        require(digest(path)==entry["sha256"] and path.stat().st_size==entry["bytes"],"Synthetic fixture hash differs")
        return path
    def playback(name,resource,extra=()):
        cmd=[sdk/"bin/mpv.com","--no-config","--load-scripts=no","--osc=no","--vo=null","--ao=null","--hwdec=no",
             "--force-window=no","--save-position-on-quit=no","--frames=12",*extra,resource]
        log=run(name,cmd,env,sdk/"bin")
        require("VO: [null]" in log and "End of file" in log,"No null-output decode completion: "+name)
        return log
    def sdr():
        resource=fixture_file("sdr-av-subtitle.mkv")
        log=playback("sdr-null",resource)
        require("AO: [null]" in log,"SDR audio null-output receipt absent")
        return {"clip_sha256":digest(resource),"null_video_audio":True}
    def fel():
        resource=fixture_file("cb1-p7fel.mp4")
        log=playback("fel-null",resource,("--msg-level=all=v,enhancement_pair=trace","--cb1-reference=off"))
        pairs=re.findall(r"associated BL/EL au=(\d+)/(\d+) pts=([\d.\-]+)/([\d.\-]+)",log)
        require(pairs and all(a==b and float(c)==float(d) for a,b,c,d in pairs),"No exact matched dual-layer playback evidence")
        return {"clip_sha256":digest(resource),"matched_bl_el_pairs":len(pairs),"physical_fel_reconstruction":False}
    def bd():
        disc=job/"bdmv-fixture";clean_entry(disc)
        names={"BDMV/index.bdmv","BDMV/CLIPINF/00001.clpi","BDMV/PLAYLIST/00001.mpls","BDMV/STREAM/00001.m2ts"}
        actual={}
        for f in disc.rglob("*"):
            clean_entry(f)
            if f.is_file():actual[f.relative_to(disc).as_posix()]=digest(f)
        require(names==set(actual),"Unexpected authored unencrypted BDMV inventory")
        require((disc/"BDMV/STREAM/00001.m2ts").stat().st_size<128*1024*1024,"Unexpected synthetic fixture size")
        log=playback("bluray-null","bd://0",("--bluray-device="+str(disc),))
        require("List of available titles" in log,"No actual BD demux evidence")
        return {"fixture_sha256":actual,"real_bd_demux":True}
    case("sdr-null",sdr);case("fel-null",fel);case("bluray-null",bd)
    def bdj_static():
        if not a.app_job:
            raise FileNotFoundError("No app job supplied for bundled BD-J static inventory check")
        appjob = a.app_job.resolve(strict=True)
        ar = read(appjob / "receipt.json")
        bundle = Path(ar["run_path"]).resolve(strict=True).parent
        return verify_bdj_runtime_layout(bundle)
    case("bdj-runtime-static-inventory", bdj_static)
    def app():
        if not a.app_job:raise FileNotFoundError("No successful current app receipt supplied")
        appjob=a.app_job.resolve(strict=True);ar=read(appjob/"receipt.json")
        require(ar["state"]=="passed" and ar["engine"]=="native-sdk-direct" and ar["sources"]==heads
                and ar["native_sdk_sha256"]==pin and ar["native_receipt_sha256"]==digest(job/"receipt.json"),
                "Not the corresponding completed same-job Flutter app")
        exe=Path(ar["run_path"]).resolve(strict=True);bundle=exe.parent
        require(bundle.is_relative_to(appjob),"App bundle escaped current job")
        verify_bundle(sdk,pin,bundle)
        checkout=appjob/"src"
        git=["git","-c","safe.directory="+checkout.as_posix(),"-C",str(checkout)]
        compile_head=sp.check_output(git+["rev-parse","HEAD"],text=True).strip()
        require(compile_head==ar["sources"]["yuplayer"],"Compiled app checkout source identity changed")
        require(not sp.check_output(git+["status","--porcelain","--untracked-files=no"],text=True).strip(),
                "Tracked compiled app checkout changed")
        verifier=(a.app_validator or checkout/"scripts/windows/verify_qa_bundle_contract.py").absolute()
        require(verifier.is_file(),"Explicit trusted QA app validator required for frozen old app")
        clean_entry(verifier)
        verifier_checkout=verifier.parent.parent.parent
        vgit=["git","-c","safe.directory="+verifier_checkout.as_posix(),"-C",str(verifier_checkout)]
        vhead=sp.check_output(vgit+["rev-parse","HEAD"],text=True).strip()
        require(not sp.check_output(vgit+["status","--porcelain","--untracked-files=normal"],text=True).strip(),
                "Validation tool checkout has local changes")
        verifier_proof={"source_revision":vhead,
                        "files":{n:digest(verifier.parent/n) for n in
                                 (verifier.name,"verify_native_qa_sdk.py","verify_dv_runtime_abi.py")},
                        "external":a.app_validator is not None}
        run("app-actual-qa",[sys.executable,"-B",verifier,"--bundle",bundle,"--sdk",sdk,
                            "--manifest-sha256",pin,"--receipt",appjob/"receipt.json"],env)
        # Both requested Dart contracts are used when available in THIS exact app
        # checkout. The frozen pre-validator app uses original static identity
        # plus the independent actual Python QA profile.
        dart=Path(os.environ.get("YU_DART_EXE", r"C:\flutter\bin\cache\dart-sdk\bin\dart.exe"))
        if not dart.is_file():
            import shutil
            dart=Path(shutil.which("dart.exe") or "")
        require(dart.is_file(),"Dart unavailable")
        package=checkout/".dart_tool/package_config.json"
        require(package.is_file(),"No actual app Dart package configuration")
        base=[dart,"--packages="+str(package)]
        qa=a.app_validator is None and (checkout/"scripts/windows/native_qa_contract_cli.dart").is_file()
        for kind in ("identity","bundle"):
            script=checkout/f"scripts/windows/verify_{kind}_contract.dart"
            if qa:
                run("app-dart-"+kind,base+[script,"--native-qa",bundle,sdk,pin,appjob/"receipt.json"],os.environ.copy(),checkout)
            elif kind=="identity":
                run("app-dart-identity-static",base+[script],os.environ.copy(),checkout)
        return {"app_receipt_sha256":digest(appjob/"receipt.json"),"runner":str(exe),
                "actual_qa_validator":str(verifier),"validator_identity":verifier_proof,"compiled_app_revision":compile_head,"dart_native_qa_profiles":qa,
                "identity_static_checked":True,
                "physical_output":False,"formal_release":False}
    case("app-qa-contract",app)
    report["state"]="passed" if all(r["state"]=="passed" for r in report["results"].values()) else "incomplete"
    save()
    return 0 if report["state"]=="passed" else 1
if __name__=="__main__":raise SystemExit(main())
