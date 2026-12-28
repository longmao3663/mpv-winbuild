"""Pack V9 offline-only green bundle, refusing mismatched sources or engine payloads."""
import argparse, hashlib, json, os, stat, subprocess, zipfile
from pathlib import Path
p=argparse.ArgumentParser()
p.add_argument("--root",type=Path,required=True)
p.add_argument("--receipt",type=Path,required=True)
p.add_argument("--out",type=Path,required=True)
a=p.parse_args()
root=a.root.resolve(strict=True)
ws=root/"qa/v9-sol/ws"
receipt=a.receipt.resolve(strict=True)
out=a.out
def require(x,msg):
    if not x: raise SystemExit(msg)
def sha(path):
    return hashlib.file_digest(path.open("rb"),"sha256").hexdigest()
def safe(path):
    path=path.absolute()
    require(path.is_relative_to(root),"Path outside approved workspace")
    while path!=root:
        s=path.lstat()
        require(not stat.S_ISLNK(s.st_mode) and not (getattr(s,"st_file_attributes",0)&0x400),"Reparse point: "+str(path))
        path=path.parent
require(receipt.parent==ws/"qa","Wrong receipt location")
require(out.parent.resolve(strict=True)==root/"dist" and not out.exists() and out.suffix==".zip","Use new ZIP under existing dist")
rc=json.loads(receipt.read_text("utf-8-sig"))
app=root/"FlyNarwhal-dvinfo"
release=Path(rc["release"])
require(release.resolve()==ws/"FlyNarwhal-dvinfo/build/windows/x64/runner/Release","Unexpected release tree")
require(rc["physical_output_enabled"] is False and "YU_WINDOWS_TVLED_V8_FILM_EXPERIMENT=false" in rc["flags"],"Physical entry must stay disabled")
require(rc["engine"]=="a3537c1e72323d66cbefe14e8dd4721d2edd209e","Wrong CB1 engine")
for flag in ("YU_WINDOWS_DV_DUAL_LAYER_NATIVE_CB1_HDR10=true","YU_WINDOWS_DV_DUAL_LAYER_COPYBACK_CB1_HDR10=true","YU_WINDOWS_TVLED_V8_UI_PREVIEW=true"):
    require(flag in rc["flags"],"Missing required flag: "+flag)
for name,h in rc["source_hashes"].items():
    require(sha(app/name)==h and sha(ws/"FlyNarwhal-dvinfo"/name)==h,"Source diverged: "+name)
git=["git","-c","safe.directory="+app.as_posix(),"-C",str(app)]
source_commit=subprocess.check_output(git+["rev-parse","HEAD"],text=True).strip()
require(not subprocess.check_output(git+["status","--porcelain"],text=True).strip(),"Source worktree must be checkpointed before packaging")
core=root/"qa/v9-core/yu-tvled-v9.exe"
pin=sha(core)
require(pin==json.loads((core.parent/"verified.json").read_text())["sha256"],"Unverified V9 host")
require("YU_WINDOWS_TVLED_V9_STATUS_SHA256="+pin in rc["flags"],"Wrong V9 Dart pin")
require(pin.encode() in (release/"data/app.so").read_bytes().lower(),"Missing compiled V9 Dart pin")
film=rc.get("film_test_candidate",False) is True
film_pin=""
pattern_pin=""
if film:
    film_pin="2bfd4545d109b3d253353f2bf5cf41d8106e11425ebf10b6e98147f800269537"
    film_report_sha="76b75fa0a1f2f042bddcfed3a21a92e476253a4695cab97e10123f7c37338cee"
    native=root/"qa/v9-core15/yu-tvled-v9-hdr42212-p7-stream15-once.exe"
    native_report=root/"qa/v9-core15/stream15-preflight-verification.json"
    require(rc["tests_skipped"] is False and rc["film_sha256"]==film_pin and rc["film_report_sha256"]==film_report_sha,"Film test receipt mismatch")
    require("YU_WINDOWS_TVLED_V9_FILM_TEST=true" in rc["flags"] and "YU_WINDOWS_TVLED_V9_FILM_SHA256="+film_pin in rc["flags"],"Film test Dart defines not bound")
    require(sha(native)==film_pin and sha(native_report)==film_report_sha,"Native test dependency changed")
    require(json.loads(native_report.read_text())["physical_attempts"]==0,"Unexpected fixture evidence")
    require(film_pin.encode() in (release/"data/app.so").read_bytes().lower(),"Missing compiled native film pin")
    pattern_pin="5ecc72a70a14af909e038b7c853ac02942237aebd2c4a66df2ebb96ea9e6e266"
    require(rc.get("pattern_test_sha256")==pattern_pin and "YU_WINDOWS_TVLED_V9_PATTERN_SHA256="+pattern_pin in rc["flags"], "Original pattern pin missing")
    require(sha(root/"qa/v9-pattern/KodiTvled-WCG-HDR42212-Off.exe")==pattern_pin, "Original pattern executable changed")
    require(pattern_pin.encode() in (release/"data/app.so").read_bytes().lower(),"Missing compiled pattern pin")
else:
    require("YU_WINDOWS_TVLED_V9_FILM_TEST=true" not in rc["flags"],"Unexpected film test flag in offline package")

for name,key in (("YUPlayer.exe","launcher_sha256"),("data/app.so","aot_sha256"),("libmpv-2.dll","libmpv_sha256")):
    require(sha(release/name)==rc[key],"Build receipt mismatch: "+name)
install=ws/"FlyNarwhal-dvinfo/build/windows/x64/install_manifest.txt"
require(sha(install)==rc["install_manifest_sha256"],"Inventory receipt mismatch")
files={}
def add(name,path):
    safe(path)
    require(path.is_file() and not name.startswith("/") and "\\" not in name and ".." not in name.split("/"),"Invalid file: "+name)
    require(name.casefold() not in {n.casefold() for n in files},"Duplicate payload: "+name)
    files[name]=path
for line in install.read_text("utf-8").splitlines():
    if not line.strip(): continue
    path=Path(line)
    require(path.resolve().is_relative_to(release.resolve()),"Install path escaped")
    add(path.relative_to(release).as_posix(),path)
for name in ("YUPlayer.exe","WebView2Loader.dll"):
    if name not in files: add(name,release/name)
actual={x.relative_to(release).as_posix() for x in release.rglob("*") if x.is_file()}
extras=actual-set(files)
if extras=={"native_assets.json"}:
    require(json.loads((release/"native_assets.json").read_text())=={"format-version":[1,0,0],"native-assets":{}},"Unexpected native assets")
    extras=set()
require(not extras and not set(files)-actual,"Inventory mismatch: "+str(extras))
sdk=ws/"FlyNarwhal-dvinfo/build/windows/x64/full_libmpv/extracted/manifest.json"
require(sha(sdk)==rc["sdk_manifest_sha256"],"SDK manifest mismatch")
for name,h in json.loads(sdk.read_text())["files"].items():
    if name.startswith("bin/") and name.lower().endswith(".dll"): target=Path(name).name
    elif name=="bin/ffprobe.exe": target="data/windows-dv/ffprobe.exe"
    elif name.startswith("licenses/"): target=name
    else: continue
    require(target in files and sha(files[target])==h,"SDK payload mismatch: "+name)
add("yu-tvled-v9.exe",core)
ref=root.parent/"kodi-tvled/Kodi-TVled-YU-reference-source"
# Frozen reference is a sibling; copy license text into the archive from the tracked original only.
license_text={name:(ref/name).read_bytes() for name in ("COPYING","NOTICE")}
readme=b"V9 offline-only QA. TV-led physical output disabled; settings preview and read-only status only. No live V8 or V9 output helper packaged. Kodi reference f7ea3838. No physical HDMI result is claimed.\n"
if film:
    readme=(f"YU Player V9 machine-bound experimental TV-led 191-frame film test. Production physical output remains disabled. Only a separately confirmed local E-disc trial may launch the fixed external native candidate at D:\\tvled-workspace\\br_dev_dv\\qa\\v9-core\\yu-tvled-v9-hdr42212-p7-stream-once.exe, SHA256={film_pin}. The native helper is not included in the ZIP. Do not move or duplicate the helper/recovery journal. No TV image or long playback guarantee.\n").encode()
entries={n:{"sha256":sha(f),"bytes":f.stat().st_size} for n,f in files.items()}
static={"BUILD-CHECK-ONLY.txt":readme,**{"licenses/kodi-tvled/"+n:b for n,b in license_text.items()}}
for n,b in static.items():
    require(n not in entries,"Duplicate static path")
    entries[n]={"sha256":hashlib.sha256(b).hexdigest(),"bytes":len(b)}
manifest=json.dumps({"purpose":("V9 machine-bound film-test application" if film else "V9 offline QA"),"reference":"f7ea38387c3958a4a9938b163d6b3074ba0ade60","source_commit":source_commit,"receipt":rc,"physical_output_enabled":False,"film_test_candidate":film,"film_test_sha256":film_pin,"pattern_test_sha256":pattern_pin,"status_sha256":pin,"files":entries},ensure_ascii=False,sort_keys=True,indent=2).encode()
partial=out.with_name(out.name+".partial")
require(not partial.exists(),"Existing partial output")
with zipfile.ZipFile(partial,"x",compression=zipfile.ZIP_DEFLATED,compresslevel=2,allowZip64=True) as z:
    for n,f in sorted(files.items()): z.write(f,n)
    for n,b in static.items(): z.writestr(n,b)
    z.writestr("v9-build-manifest.json",manifest)
with zipfile.ZipFile(partial) as z:
    require(z.testzip() is None and set(z.namelist())==set(entries)|{"v9-build-manifest.json"},"Archive inventory/CRC failed")
    for n,e in entries.items():
        with z.open(n) as f: actual_hash=hashlib.file_digest(f,"sha256").hexdigest()
        require(actual_hash==e["sha256"] and z.getinfo(n).file_size==e["bytes"],"Archive digest mismatch: "+n)
os.rename(partial,out)
print(json.dumps({"zip":str(out),"bytes":out.stat().st_size,"sha256":sha(out),"entries":len(entries),"physical_output_enabled":False,"tests_skipped":rc["tests_skipped"]}))

