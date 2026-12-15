#!/usr/bin/env python3
"""Validate exact owner-local G7 inputs; APK operations need a separate explicit owner gate."""
import argparse
import hashlib
import os
from pathlib import Path
import re
import stat
import zipfile


ROOT = Path(__file__).resolve().parent
GATE_NAME = "HDR210_G7_OWNER_LOCAL"
GATE_VALUE = "LOCAL_RIGHTS_AND_BUILD_CONFIRMED"


def allowed():
    result = {}
    groups = {"fixture": 0, "graph": 0, "wsi": 0, "native": 0}
    for line in (ROOT / "owner-pins.tsv").read_text().splitlines():
        if not line or line.startswith("#"):
            continue
        group, name, length, digest = line.split("\t")
        if (group not in groups or name in result or not re.fullmatch(r"[A-Za-z0-9_.-]+", name) or
                name in {".",".."} or name.endswith(".p010") or not 0 < int(length) < 8 * 1024 * 1024 or
                not re.fullmatch(r"[a-f0-9]{64}", digest) or (group == "native" and name != "libhdr210_g7.so")):
            raise ValueError("invalid pinned owner input")
        groups[group] += 1
        result[name] = (group, int(length), digest)
    if groups != {"fixture": 3, "graph": 23, "wsi": 2, "native": 1}:
        raise ValueError("unexpected pin cardinality")
    return result


def digest(data):
    return hashlib.sha256(data).hexdigest()


def apk_name(name, group):
    return ("lib/arm64-v8a/" if group == "native" else "assets/owner-g7/") + name


def read_local(args, name, group, size, want):
    path = getattr(args, group) if group == "native" else getattr(args, group) / name
    st = path.lstat()
    if not stat.S_ISREG(st.st_mode) or st.st_size != size:
        raise ValueError("owner input size/regular file mismatch: " + name)
    with path.open("rb") as source:
        data = source.read(size + 1)
    if len(data) != size or digest(data) != want:
        raise ValueError("owner input digest mismatch: " + name)
    return data


def verify_names(names):
    expected = {apk_name(name, r[0]) for name, r in allowed().items()}
    extras = set(names) - expected
    if (len(names) != len(set(names)) or not expected <= set(names) or
            not {"AndroidManifest.xml", "classes.dex"} <= extras or
            not extras <= {"AndroidManifest.xml", "classes.dex", "resources.arsc"}):
        raise ValueError("unexpected, missing or duplicate package member")


def check_apk(path):
    with zipfile.ZipFile(path) as apk:
        verify_names(apk.namelist())
        for name, (group,size,want) in allowed().items():
            entry = apk_name(name,group)
            if apk.getinfo(entry).file_size != size or digest(apk.read(entry)) != want:
                raise ValueError("APK member changed: " + name)


def java_pins(output):
    entries=[(n,v) for n,v in allowed().items() if v[0] != "native"]
    out = [
        "package dev.hdr210.stream1080;", "final class BundlePins {",
        "    static final boolean APPROVED_LOCAL_BUNDLE = true;",
        "    static final String[] NAMES = {" + ", ".join('"' + n + '"' for n,_ in entries) + "};",
        "    static final long[] LENGTHS = {" + ", ".join(str(v[1]) + "L" for _,v in entries) + "};",
        "    static final String[] SHA = {" + ", ".join('"' + v[2] + '"' for _,v in entries) + "};",
        "    private BundlePins() {}", "}",
    ]
    output.write_text("\n".join(out) + "\n")


def main():
    p = argparse.ArgumentParser(description=__doc__)
    sub = p.add_subparsers(dest="action", required=True)
    for action in ("inspect","enable","pack"):
        s=sub.add_parser(action)
        for name in ("native","fixture","graph","wsi"):
            s.add_argument(name,type=Path)
        if action == "enable":
            s.add_argument("java",type=Path)
        if action == "pack":
            s.add_argument("apk",type=Path)
            s.add_argument("dex",type=Path)
    s=sub.add_parser("audit")
    s.add_argument("apk",type=Path)
    a=p.parse_args()
    if a.action in ("enable","pack") and os.getenv(GATE_NAME) != GATE_VALUE:
        raise SystemExit("G7 local package not authorized; inspect does not package inputs")
    if a.action == "audit":
        check_apk(a.apk)
        print("exact packaged manifest, Dex, 28 assets and arm64 library PASS")
        return
    if a.action == "pack":
        with zipfile.ZipFile(a.apk) as base:
            if not set(base.namelist()) <= {"AndroidManifest.xml","resources.arsc"}:
                raise ValueError("APK base already has unexpected members")
        with zipfile.ZipFile(a.apk,"a",compression=zipfile.ZIP_STORED) as apk:
            apk.write(a.dex,"classes.dex")
            for name,(group,size,want) in allowed().items():
                apk.writestr(apk_name(name,group),read_local(a,name,group,size,want))
        check_apk(a.apk)
        return
    for name,(group,size,want) in allowed().items():
        read_local(a,name,group,size,want)
    if a.action == "enable":
        java_pins(a.java)
    else:
        print("PASS: 28 exact owner inputs + arm64 library verified read-only; no files copied or packaged")


if __name__ == "__main__":
    main()
