"""Relocatable, locally provisioned Windows SDK dependencies (developer builds)."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import stat
import subprocess
import sys
import uuid

PACKS = ("ucrt64", "lp-msys", "lua52-msys", "dxc", "msys-tools")
MANIFEST = "dependencies.sha256.json"


def sha(path):
    h = hashlib.sha256()
    with path.open("rb") as inp:
        for buf in iter(lambda: inp.read(1 << 20), b""):
            h.update(buf)
    return h.hexdigest()


def check_node(path):
    st = path.lstat()
    if path.is_symlink() or getattr(st, "st_file_attributes", 0) & 0x400:
        raise ValueError(f"refusing redirected toolchain entry: {path}")
    if not (stat.S_ISDIR(st.st_mode) or stat.S_ISREG(st.st_mode)):
        raise ValueError(f"not a regular filesystem entry: {path}")


def entries(base, packs=PACKS):
    for name in packs:
        first = base/name
        check_node(first)
        if not first.is_dir():
            raise ValueError(f"expected directory: {first}")
        for directory, dirs, files in os.walk(first, followlinks=False):
            for child in sorted(dirs):
                check_node(Path(directory)/child)
            for child in sorted(files):
                path = Path(directory)/child
                check_node(path)
                yield path


def relocate_pc(raw, origin, rel):
    # Never change Windows/Unix line endings or package metadata not related to a prefix.
    text = raw.decode("utf-8")
    pkg_root = origin/rel.parts[0]
    pcdir_to_root = os.path.relpath(pkg_root, (origin/rel).parent).replace("\\", "/")
    prefix = "${pcfiledir}/" + pcdir_to_root
    old = pkg_root.as_posix()
    for form in {old, str(pkg_root), old.replace("/", "\\")}:
        text = re.sub(re.escape(form) + r"(?=[/\\\s]|$)", lambda _: prefix, text,
                      flags=re.I | re.M)
    if origin.as_posix().lower() in text.lower().replace("\\", "/"):
        raise ValueError(f"unresolved foreign dependency root in {rel}")
    return text.encode("utf-8")


def verify(target):
    check_node(target)
    manifest = target/MANIFEST
    check_node(manifest)
    spec = json.loads(manifest.read_text(encoding="utf-8"))
    if spec.get("schema") != 1 or spec.get("packs") != list(PACKS):
        raise ValueError("wrong dependency inventory schema")
    expected = spec["files"]
    seen = set()
    for path in entries(target):
        name = path.relative_to(target).as_posix()
        if expected.get(name) != sha(path):
            raise ValueError(f"dependency missing/changed/untracked: {name}")
        seen.add(name)
    if not seen or seen != set(expected):
        raise ValueError("dependency inventory incomplete")
    return {"files":len(seen), "manifest_sha256":sha(manifest),
            "relocated_pc":len(spec.get("rewrites", {}))}


def prefix_probe(target, forbidden=None):
    up = target/"ucrt64"
    pkgconf = up/"bin/pkgconf.exe"
    dirs = [target/n/"lib/pkgconfig" for n in ("lp-msys", "lua52-msys", "ucrt64")]
    env = os.environ.copy()
    env.pop("PKG_CONFIG_SYSROOT_DIR",None)
    env.update(PKG_CONFIG_PATH=os.pathsep.join(map(str, dirs)), PKG_CONFIG_LIBDIR=os.pathsep.join(map(str,dirs)),
               PATH=str(up/"bin")+os.pathsep+str(Path(os.environ["SystemRoot"])/"System32"))
    results = {}
    for n in ("libavcodec","libavdevice","libavfilter","libavformat","libavutil","libswresample","libswscale","libplacebo","lua52","libbluray","zlib","freetype2","harfbuzz","vulkan"):
        def query(*args):
            return subprocess.check_output([pkgconf, *args, n], env=env, text=True, encoding="utf-8").strip()
        pcdir = Path(query("--variable=pcfiledir")).resolve(strict=True)
        if not pcdir.is_relative_to(target.resolve()):
            raise ValueError(f"{n} resolved outside toolchain: {pcdir}")
        flags = query("--cflags","--libs")
        if forbidden and str(forbidden).lower().replace("\\","/") in flags.lower().replace("\\","/"):
            raise ValueError(f"{n} retains retired flags")
        # Validate every emitted include/library search directory; Windows pkgconf quotes spaces.
        import shlex
        for token in shlex.split(flags, posix=True):
            if token.startswith(("-I","-L")) and len(token)>2:
                directory = Path(token[2:]).resolve(strict=True)
                if not directory.is_dir() or not directory.is_relative_to(target.resolve()):
                    raise ValueError(f"{n}: outside dependency search path: {directory}")
        results[n]=query("--modversion")
    return results


def activate_snapshot(partial, target):
    """Retry transient Windows directory-sharing violations; never replace a target."""
    import time
    if target!=target.resolve() or partial!=partial.resolve() or partial.parent!=target.parent or not re.fullmatch(
            re.escape(target.name)+r"\.partial-[0-9a-f]{32}",partial.name):
        raise ValueError("invalid staged dependency snapshot")
    if target.exists():raise ValueError("destination already exists; not replacing it")
    check_node(partial)
    for attempt in range(6):
        try:
            partial.rename(target)
            return
        except PermissionError as err:
            if getattr(err,"winerror",None) not in (5,32,33) or attempt==5 or target.exists():
                raise
            time.sleep(0.5*(attempt+1))


def finish_import(partial, target):
    # This may only complete an already indexed, fully verified local snapshot.
    validate=verify(partial)
    prefix_probe(partial)
    activate_snapshot(partial,target)
    print(json.dumps({**validate,"pkgconf":prefix_probe(target)},indent=2))


def provision(origin, target):
    origin = origin.resolve(strict=True)
    if target != target.resolve() or target == origin or origin in target.parents or target in origin.parents:
        raise ValueError("source and destination must be distinct, nonredirected directories")
    if target.exists():
        raise ValueError("destination exists; use deps-verify, do not overwrite it")
    target.parent.mkdir(parents=True, exist_ok=True)
    tmp = target.with_name(target.name+".partial-"+uuid.uuid4().hex)
    tmp.mkdir()
    files, rewrites = {}, {}
    for path in entries(origin):
        rel=path.relative_to(origin)
        dest=tmp/rel
        dest.parent.mkdir(parents=True, exist_ok=True)
        if path.suffix.lower()==".pc":
            raw=path.read_bytes()
            converted=relocate_pc(raw,origin,rel)
            dest.write_bytes(converted)
            original=hashlib.sha256(raw).hexdigest()
            desired=hashlib.sha256(converted).hexdigest()
            if raw!=converted:
                rewrites[rel.as_posix()]=original
        else:
            original=sha(path)
            shutil.copy2(path,dest)
            desired=original
        if sha(dest)!=desired:
            raise ValueError(f"copy did not verify: {rel}")
        files[rel.as_posix()]=desired
    spec={"schema":1,"packs":list(PACKS),"files":files,"rewrites":rewrites}
    (tmp/MANIFEST).write_text(json.dumps(spec,indent=2,sort_keys=True)+"\n",encoding="utf-8")
    prefix_probe(tmp,origin)
    activate_snapshot(tmp,target)
    print(json.dumps({**verify(target),"pkgconf":prefix_probe(target,origin)},indent=2))


if __name__=="__main__":
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("command",choices=["import","finish","verify"])
    p.add_argument("--deps-root",type=Path,required=True)
    p.add_argument("--from-deps",type=Path)
    p.add_argument("--partial",type=Path)
    a=p.parse_args()
    if a.command=="import":
        if not a.from_deps:p.error("import requires --from-deps")
        provision(a.from_deps, a.deps_root.absolute())
    elif a.command=="finish":
        if not a.partial:p.error("finish requires --partial")
        finish_import(a.partial.absolute(),a.deps_root.absolute())
    else:
        print(json.dumps({**verify(a.deps_root),"pkgconf":prefix_probe(a.deps_root)},indent=2))
