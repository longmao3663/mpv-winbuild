#!/usr/bin/env python3
"""Exact local owner assets only. Plan reads/verifies but never creates an APK."""
import argparse
import hashlib
from pathlib import Path
import re
import stat
import zipfile

BASE = Path(__file__).resolve().parent
NATIVE = "2ccdbf2bcbab29b8eff42c70d2e93c62eb8814fae1db31ca6b0f063f384a8808"


def sha(data):
    return hashlib.sha256(data).hexdigest()


def pin_rows():
    by_name = {}
    groups = {"fixture": 0, "profile": 0, "window": 0, "display": 0}
    for raw in (BASE / "assets.tsv").read_text().splitlines():
        if not raw or raw.startswith("#"):
            continue
        group, name, length, want = raw.split("\t")
        if (group not in groups or name in by_name or name == "oracle.p010" or
                not re.fullmatch(r"[A-Za-z0-9_.-]+", name) or name in {".", ".."} or
                not re.fullmatch(r"[a-f0-9]{64}", want) or not 0 < int(length) <= 8 * 1024 * 1024):
            raise ValueError(f"invalid pinned row: {name}")
        groups[group] += 1
        by_name[name] = (group, int(length), want)
    if groups != {"fixture": 2, "display": 1, "profile": 23, "window": 2}:
        raise ValueError("pinned asset set cardinality")
    return by_name


def read_exact(path, length, want):
    info = path.lstat()
    if not stat.S_ISREG(info.st_mode) or info.st_size != length:
        raise ValueError(f"not a pinned regular file/size: {path.name}")
    with path.open("rb") as source:
        data = source.read(length + 1)
    if len(data) != length or sha(data) != want:
        raise ValueError(f"pinned digest mismatch: {path.name}")
    return data


def assets(args):
    result = {}
    for name, (group, length, want) in pin_rows().items():
        source = args.display if group == "display" else getattr(args, group) / name
        result["assets/owner-g6/" + name] = read_exact(source, length, want)
    result["lib/arm64-v8a/libhdr210_g6.so"] = read_exact(args.native, 202864, NATIVE)
    return result


def generate_java(path):
    rows = pin_rows()
    fields = [
        "    static final String[] NAMES = {" + ", ".join('"' + n + '"' for n in rows) + "};",
        "    static final long[] LENGTHS = {" + ", ".join(str(t[1]) + "L" for t in rows.values()) + "};",
        "    static final String[] SHA = {" + ", ".join('"' + t[2] + '"' for t in rows.values()) + "};",
    ]
    path.write_text("package dev.hdr210.hardwarebridge;\nfinal class OwnerPins {\n" +
                    "\n".join(fields) + "\n    private OwnerPins() {}\n}\n")


def reject_names(names):
    expected = {"assets/owner-g6/" + n for n in pin_rows()}
    actual = {name for name in names if name.startswith("assets/")}
    libs = {name for name in names if name.startswith("lib/")}
    permitted_base = {"AndroidManifest.xml", "classes.dex", "resources.arsc"}
    extras = set(names) - actual - libs
    if (len(names) != len(set(names)) or actual != expected or
            libs != {"lib/arm64-v8a/libhdr210_g6.so"} or not extras <= permitted_base or
            not {"AndroidManifest.xml", "classes.dex"} <= extras):
        raise ValueError("unexpected, missing or duplicate APK content")


def check_apk(path):
    with zipfile.ZipFile(path) as apk:
        reject_names(apk.namelist())
        for name, (_, length, want) in pin_rows().items():
            member = "assets/owner-g6/" + name
            if apk.getinfo(member).file_size != length or sha(apk.read(member)) != want:
                raise ValueError(f"packaged asset mismatch: {name}")
        if sha(apk.read("lib/arm64-v8a/libhdr210_g6.so")) != NATIVE:
            raise ValueError("packaged native mismatch")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="action", required=True)
    for cmd in ("plan", "pack"):
        p = sub.add_parser(cmd)
        for arg in ("native", "fixture", "profile", "window", "display"):
            p.add_argument(arg, type=Path)
        p.add_argument("outputs", nargs=1 if cmd == "plan" else 2, type=Path)
    verify = sub.add_parser("audit")
    verify.add_argument("apk", type=Path)
    a = parser.parse_args()
    if a.action == "audit":
        check_apk(a.apk)
        print("Exact signed-archive asset and arm64 library allowlist PASS")
        return
    import os
    if a.action == "pack" and os.environ.get("HDR210_LOCAL_OWNER") != "LOCAL_RIGHTS_CONFIRMED":
        raise SystemExit("packing blocked: owner-local provenance switch not set")
    bundle = assets(a)
    if a.action == "plan":
        generate_java(a.outputs[0])
        print(f"Plan only: {len(bundle)-1} pinned assets, one exact ARM64 library; no APK written")
        return
    apk_path, dex = a.outputs
    with zipfile.ZipFile(apk_path, "r") as apk:
        if any(n.startswith(("assets/", "lib/")) or n == "classes.dex" for n in apk.namelist()):
            raise ValueError("APK base is not empty of assets/lib/classes")
    with zipfile.ZipFile(apk_path, "a", compression=zipfile.ZIP_STORED) as apk:
        apk.write(dex, "classes.dex")
        for name, data in bundle.items():
            apk.writestr(name, data)
    check_apk(apk_path)


if __name__ == "__main__":
    main()
