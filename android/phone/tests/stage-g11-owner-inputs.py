#!/usr/bin/env python3
"""Copy only verified private G11 inputs into an existing isolated source snapshot."""
import argparse
from pathlib import Path
import runpy

CHECK=runpy.run_path(str(Path(__file__).with_name("verify-dual-inputs.py")))


def checked_copy(src,dst,expected=None,sha=None):
    if not src.is_file() or src.is_symlink():
        raise ValueError(f"expected a local regular input: {src.name}")
    if expected is not None:
        if src.stat().st_size!=expected[0]:
            raise ValueError(f"wrong asset size: {src.name}")
        payload=src.read_bytes()
        CHECK["verify_bytes"](payload,expected,src.name)
    else:
        if CHECK["digest"](src)!=sha:
            raise ValueError(f"wrong library input pin: {src.name}")
        payload=src.read_bytes()
    with dst.open("xb") as file:
        file.write(payload)


def stage(old,sdr,main):
    if main.exists() and (main.is_symlink() or not main.is_dir()):
        raise ValueError("expected private scratch source main")
    manifest=main/"AndroidManifest.xml"
    if not manifest.is_file() or manifest.is_symlink():
        raise ValueError("expected clean application source snapshot")
    roots=(main/"assets",main/"jniLibs")
    if roots[0].is_symlink() or roots[1].exists() or roots[1].is_symlink():
        raise ValueError("private assets and libraries must start from a clean build")
    for mode,(table,folder,name,_,sha) in CHECK["MODES"].items():
        src=old/"assets"/folder
        dest=main/"assets"/folder
        if src.is_symlink() or not src.is_dir():
            raise ValueError(f"expected local {mode} asset directory")
        dest.mkdir(mode=0o700)
        assets=CHECK["pins"](table)
        if set(x.name for x in src.iterdir())!=set(assets):
            raise ValueError(f"{mode}: the prior approved input roster differs")
        for asset,key in sorted(assets.items()):
            checked_copy(src/asset,dest/asset,expected=key)
        srcso=sdr if mode=="SDR" else old/"jniLibs"/"arm64-v8a"/name
        outso=main/"jniLibs"/"arm64-v8a"/name
        outso.parent.mkdir(mode=0o700,parents=True,exist_ok=True)
        checked_copy(srcso,outso,sha=sha)


if __name__=="__main__":
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("existing_verified_private_main",type=Path)
    p.add_argument("sdr_candidate_so",type=Path)
    p.add_argument("private_clean_phone_src_main",type=Path)
    a=p.parse_args()
    try:
        stage(a.existing_verified_private_main.absolute(),a.sdr_candidate_so.absolute(),
              a.private_clean_phone_src_main.absolute())
    except (OSError,ValueError) as e:
        p.exit(1,f"{e}\n")
