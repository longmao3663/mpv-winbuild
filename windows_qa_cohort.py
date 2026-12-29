"""Single-lock Windows QA build, same-job helpers, Flutter and offscreen acceptance."""
import datetime, json, os
from pathlib import Path
import subprocess as sp
import sys, uuid
from windows_sdk_contract import digest

def workflow(root,out,a,heads,paths):
    from windows_workspace import build,verified,appbuild,verify_app,attest_selected,inside,save,run,tool
    from windows_tasks import job_budget
    from windows_p3_helpers import execute
    if not a.source_ffmpeg or a.reuse_root or a.sdk_archive or a.sdk_lock:
        raise ValueError("Cohort QA requires the new toolchain + verified sources and direct SDK")
    from windows_tvled_helpers import verify_nvapi
    verify_nvapi(a.nvapi_sdk)
    fixture=a.fel_fixture.resolve(strict=True)
    if digest(fixture)!="8354b1e90e394ef671fe4e387731d8b4c0b23c1ef0d03410288860c177a24db3":
        raise ValueError("Expected the known synthetic Master QA fixture before compilation")
    a.jobs=job_budget(a.jobs)
    unique=datetime.datetime.now().strftime("%Y%m%d-%H%M%S")+"-"+uuid.uuid4().hex[:8]
    runroot=inside(out,Path("cohorts")/unique);runroot.mkdir(parents=True,exist_ok=False)
    info={"schema":1,"mode":"ineligible-for-release-offscreen-qa","publishable":False,
          "physical_hdmi_tested":False,"jobs":a.jobs,"sources":heads,"steps":{},"state":"running"}
    receipt=runroot/"receipt.json"; log=runroot/"cohort.log"; env=os.environ.copy()
    def step(name,fn):
        info["step"]=name;save(receipt,info)
        value=fn();info["steps"][name]="passed";save(receipt,info)
        return value
    try:
        step("native-source-build",lambda:build(root,out,a,heads,paths))
        native=step("native-identity",lambda:verified(out,heads))
        nr=json.loads((native/"receipt.json").read_text())
        sha=nr["native_sdk"]["manifest_sha256"];sdk=native/"sdk"
        info["native"]=native.name;info["native_receipt_sha256"]=digest(native/"receipt.json")
        step("same-native-source-helpers",lambda:execute(native,paths,a.nvapi_sdk,runroot/"helpers",fixture))
        info["helpers_receipt_sha256"]=digest(runroot/"helpers"/"receipt.json")
        step("direct-sdk-app",lambda:appbuild(root,out,a,heads,paths))
        step("app-identity",lambda:verify_app(out,heads))
        from windows_short_app import resolve_job
        job=resolve_job(out); ar=json.loads((job/"receipt.json").read_text())
        if ar["native_id"]!=native.name or ar["native_receipt_sha256"]!=info["native_receipt_sha256"]:raise ValueError("Application linked a different native job")
        release=job/"src"/"build/windows/x64/runner/Release"; app=job/"src"; scripts=app/"scripts/windows"
        info["app"]=job.relative_to(root).as_posix();info["app_receipt_sha256"]=digest(job/"receipt.json")
        if not getattr(a,"basic",False):
            for target in ("verify_bundle_contract","verify_identity_contract"):
                step(target,lambda target=target:run([tool("dart.bat"),"run",scripts/(target+".dart"),"--native-qa",release,sdk,sha,job/"receipt.json"],env,log,app))
            step("verify_dv_runtime_abi",lambda:run([sys.executable,"-B",scripts/"verify_dv_runtime_abi.py",release],env,log,app))
            step("check-dv-windows",lambda:run([sys.executable,"-B",paths["mpv-winbuild"]/"hdr210/check-dv-windows.py","--sdk",sdk,"--native-qa","--manifest-sha256",sha],env,log))
        if getattr(a,"basic",False):
            verify_args=[sys.executable,"-B",paths["mpv-winbuild"]/"windows_basic_acceptance.py","--workspace",root,"--native-job",native,
                "--app-job",job,"--fixture-root",a.fixture_root,"--output",runroot/"basic"]
            for repo,path in paths.items():verify_args.extend(["--repo",f"{repo}={path}"])
            step("windows-basic-playback",lambda:run(verify_args,env,log))
        else:
            verify_args=[sys.executable,"-B",paths["mpv-winbuild"]/"windows_acceptance.py","--native-job",native,"--app-job",job,"--app-source",paths["yuplayer"],
                "--mpv-source",paths["mpv"],"--cb1-source",paths["cb1"],"--fixture-root",a.fixture_root,"--output",runroot/"baseline"]
            for case in ("W01","W02","W19","W20","W21","C32-W18"):verify_args.extend(["--case",case])
            step("windows-applicable-baseline",lambda:run(verify_args,env,log))
        attest_selected(paths,heads); info["safer_run_path"]=str(release/"YUPlayer.exe");info["state"]="passed";save(receipt,info)
        print("Validated manual-update runtime, no physical HDMI:",release/"YUPlayer.exe")
    except BaseException as e:
        info["state"]="failed";info["error"]=str(e);save(receipt,info);raise
