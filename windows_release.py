"""Explicit local Windows FULL release gate. No signing or publishing."""
import argparse
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
from windows_sdk_contract import REPOSITORIES, digest, clean_entry, require

EVIDENCE = {"cold_start_clean_pc","manual_upgrade_rollback","offline_baseline","license_review",
            "signed_tvled_helper_cohort","physical_tvled_restore","source_build_receipt"}

def inventory(root):
    # The portable application includes localized filenames; do not impose
    # SDK ASCII naming on app assets. Never traverse a redirected directory.
    found={}; seen=set()
    for directory,dirs,files in os.walk(root,followlinks=False):
        for name in dirs+files:
            path=Path(directory)/name
            clean_entry(path)
            rel=path.relative_to(root).as_posix()
            require(not name.startswith(".") and not name.endswith((" ", ".")) and
                    not re.search(r'[\\:*?<>|"\x00-\x1f]',name)
                    and not re.fullmatch(r"(?i:con|prn|aux|nul|com[1-9]|lpt[1-9])",name.split(".")[0]),
                    "Unsafe release input: "+rel)
            require(rel.casefold() not in seen,"Case-fold collision: "+rel);seen.add(rel.casefold())
            if name in files:
                require(path.is_file(),"Not a regular release input")
                if rel!="manifest.json":found[rel]=digest(path)
    return found

def read(path):
    clean_entry(path)
    return json.loads(path.read_text(encoding="utf-8"))

def qualify(bundle,sdk,receipt_path,receipt_sha,evidence_root):
    """Receipt SHA must be supplied by an independently trusted release reviewer.

    This local API does not mint evidence or establish the reviewer's identity.
    All inputs are hashed before invoking the existing formal app verifier.
    """
    for p in (bundle,sdk,receipt_path,evidence_root):
        clean_entry(p)
    require(re.fullmatch(r"[a-f0-9]{64}",receipt_sha) and digest(receipt_path)==receipt_sha,
            "Explicit trusted release receipt SHA256 mismatch")
    r=read(receipt_path)
    require(r.get("schema")==1 and r.get("kind")=="yu-windows-full-release-qualification"
            and r.get("profile")=="full" and r.get("platform")=="windows-x64"
            and r.get("state")=="passed" and r.get("publishable") is True,
            "Not a qualified Windows FULL release: QA/current dev receipts cannot package")
    require(not (bundle/"data/windows-dv/native-qa-sdk.json").exists(),"Native QA runner cannot release")
    m=read(sdk/"manifest.json")
    require(m.get("kind")!="yu-windows-native-sdk" and m.get("profile")!="qa"
            and m.get("publishable",True) is not False,"Native QA SDK cannot release")
    require(digest(sdk/"manifest.json")==r.get("sdk_manifest_sha256"),"SDK manifest not bound to receipt")
    sources=r.get("sources",{})
    require(set(sources)==REPOSITORIES and all(re.fullmatch(r"[a-f0-9]{40}",v) for v in sources.values()),
            "Incomplete exact source revisions")
    # inventory excludes a root manifest by SDK convention; bind it too if present.
    actual=inventory(bundle)
    if (bundle/"manifest.json").exists():actual["manifest.json"]=digest(bundle/"manifest.json")
    require(actual and actual==r.get("bundle_files"),"Release bundle inventory differs")
    actual_sdk=inventory(sdk)
    require(actual_sdk and actual_sdk==r.get("sdk_files") and actual_sdk==m.get("files"),
            "Release SDK inventory differs")
    require(any(n.startswith("licenses/") for n in actual_sdk),"No SDK notices")
    evidence=r.get("evidence",{})
    require(set(evidence)==EVIDENCE,"Missing independently reviewed release evidence")
    for kind,item in evidence.items():
        require(isinstance(item,dict) and item.get("status")=="passed","Unpassed release evidence: "+kind)
        path=evidence_root/(kind+".json");claim=read(path)
        require(digest(path)==item.get("sha256"),"Evidence altered: "+kind)
        require(claim.get("schema")==1 and claim.get("test")==kind and claim.get("state")=="passed"
                and claim.get("sources")==sources and claim.get("sdk_manifest_sha256")==r["sdk_manifest_sha256"]
                and claim.get("bundle_files")==actual,"Evidence not bound to this release: "+kind)
    return r

def delegate(app, bundle, sdk, r, output=None):
    app=Path(app).resolve(strict=True)
    script=app/"scripts/release/manual_portable.py"
    def git(*a):
        return subprocess.check_output(["git","-c","safe.directory="+app.as_posix(),"-C",str(app),*a],text=True).strip()
    require(git("rev-parse","HEAD")==r["sources"]["yuplayer"] and not git("status","--porcelain","--untracked-files=normal"),
            "YU Player release source is not an exact clean checkout")
    # The checked-in formal pin must describe the actual qualified sources.
    # Present legacy pins explicitly lack full TV-led and libbluray identity.
    pin=read(app/"third_party/hdr210_patches/windows-engine.lock.json")
    windows=pin["windows"]; repos=pin["repositories"]; deps=windows["runtime_dependencies"]
    locked={"mpv":repos.get("mpv-src"),"hdr210-gpu":repos.get("hdr210-gpu"),
            "cb1":windows.get("cb1_source_commit"),
            **{n:deps.get(n,{}).get("git_commit") for n in ("ffmpeg","libplacebo","libbluray")}}
    require(all(value==r["sources"][name] for name,value in locked.items()),
            "Formal Windows SDK pin not updated to exact FULL source revisions (including libbluray)")
    require(windows.get("features",{}).get("tv_led") is True,
            "Formal Windows pin does not qualify TV-led")
    clean=os.environ.copy()
    for name in ("FLYNARWHAL_V8_COMPILE_ONLY_LOCK","FLYNARWHAL_NATIVE_QA_SDK","FLYNARWHAL_NATIVE_QA_MANIFEST_SHA256","YU_TASK_CONTRACT","YU_P1_SIGNED_TRIAL_BUILD"):
        require(not clean.get(name),"Unexpected QA/experimental build environment: "+name)
    cmd=[sys.executable,"-B",str(script)]
    # Re-use actual, checked-in production SDK pin and verifier. A local release
    # qualification receipt cannot replace the app's formal lock.
    subprocess.run(cmd+["verify-windows-sdk","--sdk",str(sdk),"--extracted",str(sdk)],check=True,cwd=app,env=clean)
    # Check package inventory without creating any archive. Run the app's real
    # portable contract under the same exact checkout.
    code=("import sys; from pathlib import Path; sys.path.insert(0, str(Path(sys.argv[1]).parent)); "
          "import manual_portable as m; m.inventory(Path(sys.argv[2]),Path(sys.argv[3]),'windows-x64')")
    subprocess.run([sys.executable,"-B","-c",code,str(script),str(bundle),str(sdk)],check=True,cwd=app,env=clean)
    if output is None:return
    output=Path(output).resolve(strict=True)
    archive=Path(subprocess.check_output(cmd+["create","--platform","windows-x64","--bundle",str(bundle),
                 "--sdk",str(sdk),"--output",str(output)],text=True,cwd=app,env=clean).strip())
    require(archive.parent==output and archive.is_file(),"Unexpected package output")
    # Verify sidecar+content with production extractor in an isolated fresh
    # directory, check overlay refusal and leave the original untouched.
    with tempfile.TemporaryDirectory(prefix="yu-release-verification-",dir=output) as temp:
        target=Path(temp)
        restored=Path(subprocess.check_output(cmd+["extract",str(archive),str(target)],text=True,cwd=app,env=clean).strip())
        require(restored.parent==target and restored.is_dir(),"Unexpected extracted directory")
        after=inventory(restored)
        denied=subprocess.run(cmd+["extract",str(archive),str(target)],capture_output=True,cwd=app,env=clean)
        require(denied.returncode!=0 and inventory(restored)==after,"Extraction overlay protection failed")
    return archive

def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("command",choices=["check","create"])
    for name in ("app-source","bundle","sdk","receipt","evidence-root"):
        p.add_argument("--"+name,type=Path,required=True)
    p.add_argument("--receipt-sha256",required=True)
    p.add_argument("--output",type=Path)
    a=p.parse_args()
    if (a.command=="create") != bool(a.output):p.error("Only explicit create requires --output")
    try:
        inputs=tuple(p.absolute() for p in (a.bundle,a.sdk,a.receipt,a.evidence_root))
        bundle,sdk,receipt_path,evidence=inputs
        r=qualify(bundle,sdk,receipt_path,a.receipt_sha256,evidence)
        print(delegate(a.app_source,bundle,sdk,r,a.output) or "Qualified local FULL release input; no archive created")
    except (OSError,ValueError,KeyError,TypeError,subprocess.SubprocessError) as ex:
        sys.exit("Windows release rejected: "+str(ex))
if __name__=="__main__":main()
