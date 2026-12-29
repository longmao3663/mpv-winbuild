"""Re-run the applicable Windows baseline against a trusted current native QA job.

No physical HDMI/window swapchain, no package publishing, no user movie inputs.
The output is a machine-local test receipt rather than proof of full release.
"""
import argparse
import json
import os
from pathlib import Path
import re
import shutil
import subprocess as sp
import sys
from windows_sdk_contract import digest, verify_sdk, verify_bundle

CASES = ("C32-W18", "W01", "W02", "W19", "W20", "W21")
FIXTURES = ("cb1-p7fel-long.mp4", "cb1-p7fel.mp4", "cb1-p7fel-alt.mp4")
# Exclude only tests that need POSIX permission behavior; run those on Linux.
WINDOWS_PORTABLE_TESTS = (
    "test_windows_real_zip_and_no_native_updater",
    "test_windows_probe_integrity_and_allowlist",
    "test_refuse_previous_linux_pin_in_windows_sdk",
    "test_windows_build_sdk_inventory_and_cache",
    "test_windows_build_rejects_wrong_sdk_and_stale_link_files",
    "test_refuse_wrong_or_mixed_windows_libplacebo_abi",
    "test_refuse_legacy_windows_main_executable",
    "test_refuse_invalid_or_unknown_windows_plugin_runtime",
    "test_refuse_old_helpers_and_sensitive_files",
    "test_refuse_mixed_engine_and_stale_version",
    "test_refuse_symlink_and_corrupted_archive",
)

def read_json(path):
    return json.loads(path.read_text(encoding="utf-8"))

def same_head(repo, expected):
    head = sp.check_output(["git","-c","safe.directory="+repo.as_posix(),"-C",repo,"rev-parse","HEAD"],text=True).strip()
    dirty = sp.check_output(["git","-c","safe.directory="+repo.as_posix(),"-C",repo,"status","--porcelain","--untracked-files=normal"],text=True).strip()
    if head != expected or dirty:
        raise ValueError(f"Source identity changed: {repo.name}")

def run(argv, env, log, *, cwd=None, timeout=300, expected=0):
    with log.open("wb") as f:
        f.write((sp.list2cmdline(map(str,argv))+"\n").encode())
        f.flush()
        proc = sp.run(list(map(str,argv)), env=env, cwd=cwd, stdout=f, stderr=sp.STDOUT,
                      timeout=timeout, creationflags=sp.CREATE_NO_WINDOW)
    if proc.returncode != expected:
        raise RuntimeError(f"Expected rc={expected}, got {proc.returncode}: {log.name}")
    return log.read_text(encoding="utf-8", errors="replace")

def main():
    p=argparse.ArgumentParser(description=__doc__)
    for name in ("native-job","mpv-source","cb1-source","app-source","fixture-root","output"):
        p.add_argument("--"+name,type=Path,required=True)
    p.add_argument("--app-job",type=Path)
    p.add_argument("--case",action="append",choices=CASES,required=True)
    a=p.parse_args()
    if os.name!="nt":raise SystemExit("Windows only")
    job=a.native_job.resolve(strict=True)
    receipt=read_json(job/"receipt.json")
    if receipt.get("state")!="passed" or "native_sdk" not in receipt:
        raise ValueError("Requires a successful current native QA SDK job")
    sha=receipt["native_sdk"]["manifest_sha256"]
    sdk=job/"sdk"
    meta=verify_sdk(sdk,sha)
    if meta["sources"] != receipt["sources"]:
        raise ValueError("Native receipt differs from SDK")
    heads=meta["sources"]
    mpv=a.mpv_source.resolve(strict=True);cb=a.cb1_source.resolve(strict=True)
    app=a.app_source.resolve(strict=True)
    for src,name in ((mpv,"mpv"),(cb,"cb1"),(app,"yuplayer")):same_head(src,heads[name])
    cc=Path(receipt["tools"]["gcc"]["path"]).resolve(strict=True)
    if digest(cc)!=receipt["tools"]["gcc"]["sha256"]:
        raise ValueError("Native compiler changed")
    fixture=a.fixture_root.resolve(strict=True)
    manifest=read_json(fixture/"fixture-manifest.json")
    if manifest.get("purpose")!="Windows local synthetic DV regression only":
        raise ValueError("Expected original synthetic fixture provenance")
    for n in FIXTURES:
        path=fixture/n
        info=manifest["files"][n]
        if path.is_symlink() or path.resolve()!=path or path.stat().st_size!=info["bytes"] or digest(path)!=info["sha256"]:
            raise ValueError(f"Invalid fixture: {n}")
    out=a.output.resolve()
    out.mkdir(parents=True,exist_ok=False)
    env=os.environ.copy()
    system=Path(env["SystemRoot"])/"System32"
    clean=env.copy();clean["PATH"]=os.pathsep.join(map(str,(sdk/"bin",system,Path(env["SystemRoot"]))))
    clean.pop("TVLED_LAB_WARP",None)
    compile_env=clean.copy();compile_env["PATH"]=str(cc.parent)+os.pathsep+clean["PATH"]
    report={"kind":"offline-windows-baseline","native_receipt_sha256":digest(job/"receipt.json"),
            "native_sdk_manifest_sha256":sha,"sources":heads,"fixture_manifest_sha256":digest(fixture/"fixture-manifest.json"),
            "fixture_sha256":{n:manifest["files"][n]["sha256"] for n in FIXTURES},
            "physical_hdmi":False,"formal_release":False,"results":{},
            "not_claimed":["real device output/restore","formal signing","clean PC install","UI playback/presentation",
                           "full W02 Flutter suite unless run separately","DV-18 authenticated physical helper admission"]}
    def save():
        (out/"acceptance.json").write_text(json.dumps(report,indent=2,sort_keys=True)+"\n",encoding="utf-8")
    save()
    def go(argv, name, **kw):
        return run(argv,kw.pop("env",clean),out/(name+".log"), **kw)
    def current_app():
        if a.app_job is None:raise FileNotFoundError("Requires corresponding successful app job")
        aj=a.app_job.resolve(strict=True);r=read_json(aj/"receipt.json")
        if (r["state"]!="passed" or r["sources"]!=heads or r["engine"]!="native-sdk-direct"
            or r.get("native_sdk_sha256")!=sha or r.get("native_receipt_sha256")!=digest(job/"receipt.json")):
            raise ValueError("App receipt does not identify same native SDK source state")
        release=Path(r["run_path"]).resolve(strict=True).parent
        if not release.is_relative_to(aj):
            raise ValueError("Application escaped job")
        verify_bundle(sdk,sha,release)
        return aj/"src",release
    def w01():
        checkout,bundle=current_app()
        go([sys.executable,"-B",checkout/"scripts/windows/verify_dv_runtime_abi.py",bundle],"W01-abi")
        dart=shutil.which("dart.bat")
        if not dart:raise FileNotFoundError("Dart executable missing")
        pkg=checkout/".dart_tool/package_config.json"
        if not pkg.is_file():raise FileNotFoundError("App package configuration missing")
        base=[dart,"--packages="+str(pkg)]
        go(base+["scripts/windows/verify_identity_contract.dart"],"W01-identity-static",cwd=checkout,env=env)
        # Confirm ordinary QA is NOT a formal installation bundle: run the *real*
        # validators, require exact rejection reason rather than treating refusal
        # as release success. No substitution, no fake helper.
        for name in ("verify_bundle_contract","verify_identity_contract"):
            text=go(base+[f"scripts/windows/{name}.dart","x64",bundle],
                    "W01-formal-"+name,cwd=checkout,env=env,expected=1)
            if "Windows native install helper" not in text or "missing" not in text.lower():
                raise RuntimeError(f"{name}: expected release-only helper rejection")
        return "QA SDK DLL/probe/notices and actual ABI pass; static identity passes; formal installation bundle correctly rejected (no InstallHelper)"
    def w02():
        checkout,_=current_app()
        flutter=shutil.which("flutter.bat")
        if not flutter:raise FileNotFoundError("Flutter missing")
        tests=sorted((checkout/"test/services/player").glob("windows_*_test.dart"))
        tests+=sorted((checkout/"test/services/player").glob("*refresh*_test.dart"))
        tests += [checkout/"test/tooling/windows_bundle_contract_test.dart",checkout/"test/providers/manual_portable_release_gate_test.dart"]
        go([flutter,"test","--no-pub","--reporter","expanded","--concurrency=2",*tests],
           "W02-targeted",cwd=checkout,env=env,timeout=1200)
        return f"{len(tests)} applicable test files; assertion/pass-skip counts in Flutter log (not full library)"
    def portable():
        go([sys.executable,"-B","-m","unittest","-v",*("test_manual_portable.ManualPortableTest."+t for t in WINDOWS_PORTABLE_TESTS)],
           "C32-W18-portable",cwd=app/"scripts/release",env=env)
        return f"{len(WINDOWS_PORTABLE_TESTS)} Windows-applicable portable contract fixture tests, not package/release acceptance"
    def w19():
        log=go([sys.executable,"-B",mpv/"test/windows-dv-dual-hwdec.py","--mpv",sdk/"bin/mpv.exe",
                "--fixture",fixture/FIXTURES[0],"--output",out/"W19"],"W19-decode",timeout=600)
        if "PASS 13 exact frame samples" not in log:raise RuntimeError("Missing exact dual-decoder acceptance")
        return "13 exact SW/copyback/disable/live switch/EL-off receipt samples; no visible display"
    def w20():
        exe=out/"W20-native-gpu.exe"
        go([cc,"-std=gnu17","-O2","-I"+str(sdk/"include"),mpv/"test/windows-dv-native-gpu.c",
            sdk/"lib/libmpv.dll.a","-ld3d11","-ldxgi","-o",exe],"W20-compile",env=compile_env)
        hashes={}
        for mode in ("software","copyback","stage","native"):
            evidence=out/("W20-"+mode+"-engine.log")
            stdout=go([exe,mode,fixture/FIXTURES[0],evidence],"W20-"+mode,timeout=300)
            if not evidence.is_file() or evidence.stat().st_size==0:
                raise RuntimeError(f"No GPU evidence published: {mode}")
            pairs=re.findall(r"^NATIVE_RENDER mode="+mode+r" pts=([0-9.]+) BL=\S+ EL=\S+ fnv64=([0-9a-f]{16})$",stdout,re.M)
            if len(pairs)!=4 or {float(pts) for pts,h in pairs}!={1.,2.,3.,4.}:
                raise RuntimeError(f"Incomplete exact render evidence: {mode}")
            hashes[mode]=dict(pairs)
        equivalent=all(h==hashes["software"] for h in hashes.values())
        (out/"W20-render-hashes.json").write_text(json.dumps({"exactly_equal":equivalent,"hashes":hashes},indent=2))
        return "4 offscreen render-mode assertions passed; exact output hash equality="+str(equivalent)+" (differing hashes require separate tolerance analysis)"
    def w21():
        exe=out/"W21-fel.exe";prefix=job/"prefix"
        ff=prefix/"ffmpeg";lp=prefix/"libplacebo"
        go([cc,"-std=gnu17","-O2","-DTVLED_V8_FEL_ORACLE=1",
            *("-I"+str(d) for d in (ff/"include",lp/"include",cb/"src")),
            mpv/"test/windows-tvled-fel.c",prefix/"cb1/lib/libdvbridge_sdr_d3d11.a",
            lp/"lib/libplacebo.dll.a",ff/"lib/libavformat.dll.a",ff/"lib/libavcodec.dll.a",ff/"lib/libavutil.dll.a",
            "-ld3d11","-ld3dcompiler","-ldxgi","-ldxguid","-lole32","-luuid","-o",exe],
           "W21-compile",env=compile_env)
        shader=mpv/"video/out/d3d11/tvled_carrier.hlsl"
        for mode,opts,phase in (("left",[],"LEFT"),("topleft",["--synthetic-top-left"],"TOP_LEFT"),
                                ("hardware-copy",["--hardware-copy"],"LEFT"),
                                ("swap",["--fault-chroma-swap"],None),("phase",["--fault-chroma-phase"],None)):
            log=go([exe,shader,fixture/FIXTURES[1],fixture/FIXTURES[2],*opts],"W21-"+mode,
                   timeout=300,expected=0 if phase else 1)
            stats=[s for s in log.splitlines() if s.startswith("V8_P5 ")]
            if phase:
                expect=f"phase={phase} samples=512 max=0/0/0 sum=0/0/0 differing=0/0/0 "
                if len(stats)!=5 or any(expect not in s for s in stats) or not re.search(
                        r"PASS: .*41472000 pixels, 30720 metadata copies; offline, no display",log):
                    raise RuntimeError("Unexpected FEL integer/carrier oracle result: "+mode)
                if mode=="hardware-copy":
                    for size in ("3840x2160","1920x1080"):
                        if len(re.findall(r"^P5_DUAL_HW .*size="+size+r" device=d3d11va frames=d3d11 texture=P010 download=p010le$",log,re.M))<5:
                            raise RuntimeError("Missing per-layer native HW proof")
            elif len(stats)!=1 or not (m:=re.search(r"differing=0/(\d+)/(\d+)",stats[0])) or int(m[1])+int(m[2])==0:
                raise RuntimeError("Fault injection failed to detect chroma mismatch: "+mode)
        return "3 positive and 2 intentional negative cases; 5x512 independent integer locations + 41472000 carrier pixels & 30720 metadata copies per positive control; no HDMI"
    implement={"C32-W18":portable,"W01":w01,"W02":w02,"W19":w19,"W20":w20,"W21":w21}
    for case in dict.fromkeys(a.case):
        try:
            detail=implement[case]()
            result={"status":"passed_applicable_subset","detail":detail}
        except FileNotFoundError as ex:
            result={"status":"blocked","detail":str(ex)}
        except (ValueError,RuntimeError,sp.SubprocessError,OSError) as ex:
            result={"status":"failed","detail":str(ex)}
        report["results"][case]=result
        print(case,result,flush=True);save()
    return 0 if all(r["status"]=="passed_applicable_subset" for r in report["results"].values()) else 1

if __name__=="__main__":raise SystemExit(main())
