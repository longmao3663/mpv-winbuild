#!/usr/bin/env python3
"""Read-only check of the two local native graph inputs or an existing unsigned owner archive."""
import argparse
import hashlib
import re
import runpy
import subprocess
import zipfile
from pathlib import Path

PHONE=Path(__file__).resolve().parents[1]
APP=PHONE/"src/main"
RECORDS=APP/"resources/META-INF/hdr210"
APPLICATION_ID="dev.hdr210.phone.preview.dual.g11m2ts"
VERSION_CODE=106
VERSION_NAME="1.4.1-g11-m2ts"
MODES={
    "SDR": ("preview-pins.tsv","owner-hdr210-preview","libhdr210_preview.so","NativePreview",
            "9f7d1c7df7d9335472492838176cfe83eddc6d929aeda10411ff01b2e90f1fc7"),
    "PQ": ("pq-preview-pins.tsv","owner-hdr210-pq-preview","libhdr210_hdrpreview.so","NativeHdrPreview",
           "887da45dd020099da3e1bb0f9295d3207b170eb27f8f368fc284788ebd2760ba")
}

def pins(name):
    checked={}
    for row in (RECORDS/name).read_text().splitlines():
        n,l,h=row.split("\t")
        if (not re.fullmatch(r"[A-Za-z0-9_]{1,48}\.(spv|settings|bin)",n) or n in checked
                or not re.fullmatch(r"[a-f0-9]{64}",h) or not l.isdecimal() or not 0<int(l)<=2**20):
            raise ValueError(f"bad name in {name}")
        checked[n]=(int(l),h)
    if len(checked)!=25:
        raise ValueError(f"expected 25 entries in {name}")
    return checked

def verify_bytes(data,key,n):
    if (len(data),hashlib.sha256(data).hexdigest())!=key:
        raise ValueError(f"unexpected length or SHA-256 of {n}")

def digest(path):
    with path.open("rb") as f:
        return hashlib.file_digest(f,"sha256").hexdigest()

def inputs(cwd, nm, readelf):
    for mode,(manifest,directory,lib,symbol,sha) in MODES.items():
        asset_dir=cwd/"assets"/directory
        expected=pins(manifest)
        found={p.name for p in asset_dir.iterdir()}
        if set(expected)!=found or any(p.is_symlink() or not p.is_file() for p in asset_dir.iterdir()):
            raise ValueError(f"{mode}: only expected assets in the exact private mode directory")
        for n,key in expected.items():
            verify_bytes((asset_dir/n).read_bytes(),key,directory+"/"+n)
        native=cwd/"jniLibs"/"arm64-v8a"/lib
        if native.is_symlink() or digest(native)!=sha:
            raise ValueError(f"{mode}: wrong pinned native build")
        expected_sym={"Start","Stage","Commit","Finish","Stop"}|({"Metrics","EnableControllerPhases","ControllerPhases"}
                                                              if mode=="SDR" else {"OutputDiagnostic"})
        names=subprocess.check_output([nm,"-D","--defined-only",native],text=True)
        jni={x for x in (line.split()[-1] for line in names.splitlines()) if x.startswith("Java_")}
        if jni!={f"Java_dev_hdr210_preview_{symbol}_native{x}" for x in expected_sym}:
            raise ValueError(f"{mode}: wrong JNI exports")
        text=subprocess.check_output([readelf,"-hldW",native],text=True)
        align=[line.split()[-1] for line in text.splitlines() if line.lstrip().startswith("LOAD ")]
        if "AArch64" not in text or not align or set(align)!={"0x4000"}:
            raise ValueError(f"{mode}: wrong ABI or load alignment")
        print(f"{mode}: verified 25 assets, ARM64 ELF SHA, 16 KiB LOAD, expected {len(expected_sym)} JNI exports")

def archive(path,apk_tools,ac3_stage=None):
    if path.is_symlink():
        raise ValueError("do not validate a linked archive")
    with zipfile.ZipFile(path) as z:
        if z.testzip() is not None or len(z.namelist())!=len(set(z.namelist())):
            raise ValueError("invalid archive")
        assets={"assets/av-test.mp4","assets/pq-test.mp4"}
        libs=set()
        if ac3_stage is not None:
            verify=runpy.run_path(str(PHONE/"compat-ac3/verify.py"))["verify"]
            libs.update(verify(z,ac3_stage,"arm64-v8a"))
        for manifest,directory,lib,_,sha in MODES.values():
            for n,key in pins(manifest).items():
                label=f"assets/{directory}/{n}"
                assets.add(label)
                verify_bytes(z.read(label),key,label)
            native=f"lib/arm64-v8a/{lib}"
            libs.add(native)
            if (z.getinfo(native).compress_type!=zipfile.ZIP_STORED
                    or hashlib.sha256(z.read(native)).hexdigest()!=sha):
                raise ValueError(f"wrong native archive digest {lib}")
            if z.read("META-INF/hdr210/"+manifest)!=(RECORDS/manifest).read_bytes():
                raise ValueError("runtime pin table changed")
        if {n for n in z.namelist() if n.startswith("assets/")}!=assets or {n for n in z.namelist() if n.startswith("lib/")}!=libs:
            raise ValueError("archive assets/native roster mismatch")
        for label in ("av-test.mp4","pq-test.mp4"):
            if z.read("assets/"+label)!=(APP/"assets"/label).read_bytes():
                raise ValueError("public test fixture changed")
    subprocess.run([apk_tools/"zipalign","-c","-P","16","4",path],check=True)
    badging=subprocess.check_output([apk_tools/"aapt2","dump","badging",path],text=True)
    header=f"package: name='{APPLICATION_ID}' versionCode='{VERSION_CODE}' versionName='{VERSION_NAME}'"
    if (not badging.startswith(header) or "minSdkVersion:'26'" not in badging or "targetSdkVersion:'35'" not in badging
            or "launchable-activity: name='dev.hdr210.phone.CinemaActivity'" not in badging
            or "映潮 G11 M2TS" not in badging):
        raise ValueError("unsigned install identity, API or launcher is unexpected")
    manifest=subprocess.check_output([apk_tools/"aapt2","dump","xmltree",path,"--file","AndroidManifest.xml"],text=True)
    if (APPLICATION_ID not in manifest or any(x in manifest for x in
            ("uses-permission","debuggable","testOnly","E: service","E: receiver","E: provider"))
            or manifest.count("E: activity ")!=2):
        raise ValueError("package or permission/component footprint do not match")
    private=next((x for x in manifest.split("E: activity ")[1:] if '"dev.hdr210.preview.PreviewActivity"' in x),"")
    if not re.search(r":exported\([^)]+\)=false",private) or "E: intent-filter" in private:
        raise ValueError("preview is not private")
    sign=subprocess.run([apk_tools/"apksigner","verify",path],stdout=subprocess.PIPE,stderr=subprocess.STDOUT)
    if not sign.returncode or b"Missing META-INF/MANIFEST.MF" not in sign.stdout or b"APK Sig Block 42" in path.read_bytes():
        raise ValueError("expected unsigned archive")
    print("Verified existing unsigned owner archive; no modifications")

if __name__=="__main__":
    p=argparse.ArgumentParser(description=__doc__)
    s=p.add_subparsers(dest="task",required=True)
    i=s.add_parser("inputs")
    i.add_argument("private_main",type=Path)
    i.add_argument("ndk_llvm_bin",type=Path)
    a=s.add_parser("archive")
    a.add_argument("unsigned_apk",type=Path)
    a.add_argument("android_build_tools_35",type=Path)
    a.add_argument("--ac3-stage",type=Path,help="require the verified optional ARM64 AC-3 extension")
    args=p.parse_args()
    if args.task=="inputs":
        inputs(args.private_main,args.ndk_llvm_bin/"llvm-nm",args.ndk_llvm_bin/"llvm-readelf")
    else:
        archive(args.unsigned_apk,args.android_build_tools_35,args.ac3_stage)
