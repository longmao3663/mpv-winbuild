"""In-place FFmpeg configure cache contract, not a compiler-object cache.

A cache hit is allowed only under the *same* build/source/install paths and
complete input fingerprints. A per-job output tree with a new prefix cannot
reuse config generated in a previous job. Use a separate stable task namespace
and lock; do not copy config.mak or replace paths inside it.
"""
import contextlib
import hashlib
import json
import os
from pathlib import Path
import re
import stat
import uuid

CONFIG_FILES = (
    "Makefile", "config.h", "config.asm", "config_components.h",
    "config_components.asm", "config.log", "ffbuild/config.mak",
    "ffbuild/config.sh", "ffbuild/config.fate", "ffbuild/.config",
    "doc/config.texi", "libavutil/avconfig.h",
)
MARKER = ".yu-ffmpeg-config-v1.json"

def sha(path):
    h = hashlib.sha256()
    with path.open("rb") as stream:
        for data in iter(lambda: stream.read(1 << 20), b""):
            h.update(data)
    return h.hexdigest()

def hash_json(value):
    return hashlib.sha256(json.dumps(value, ensure_ascii=True,
        sort_keys=True, separators=(",", ":")).encode("ascii")).hexdigest()

def plain(path, directory=False):
    path = Path(path).absolute()
    st = path.lstat()
    if (path.resolve(strict=True) != path
        or stat.S_ISLNK(st.st_mode)
        or getattr(st, "st_file_attributes", 0) & 0x400
        or not (stat.S_ISDIR(st.st_mode) if directory else stat.S_ISREG(st.st_mode))):
        raise ValueError(f"redirected or unsupported input: {path}")
    return path

def tree_digest(root, source=False):
    """Hash actual bytes, not just mtimes, lockfile or HEAD labels."""
    root = plain(root, directory=True)
    records = {}
    stack = [root]
    while stack:
        d = stack.pop()
        for p in d.iterdir():
            if source and p.name == ".git":
                # Git object database isn't consumed by configure; the caller
                # separately supplies exact source/submodule identities.
                continue
            rel = p.relative_to(root).as_posix()
            st = p.lstat()
            if stat.S_ISDIR(st.st_mode):
                plain(p, directory=True)
                stack.append(p)
            else:
                records[rel] = sha(plain(p))
    return hash_json({"path": root.as_posix(), "files": records})

def namespace(root, profile, task):
    """Stable, separate QA/FULL and task directories inside designated cache."""
    if profile not in {"qa", "full"} or not re.fullmatch(r"[a-zA-Z0-9][a-zA-Z0-9_-]{0,79}", task):
        raise ValueError("invalid configure cache namespace")
    root = plain(root, directory=True)
    p = root / profile / task / "ffmpeg"
    if p.resolve() != p:
        raise ValueError("redirected configure namespace")
    return p

def fingerprint(*, namespace_root, build, source, prefix, command, env,
                source_revisions, input_roots, input_files):
    """All arguments are already-resolved complete configure inputs.

    input_roots: mapping of labels to complete compiler/runtime/support,
    SDK/dependency, shell binaries/data and toolchain trees (do not omit
    system tool roots or PATH fallbacks). source_revisions includes Git HEAD
    and every nested gitlink; input_files contains scripts and individual
    tools outside those trees. env is the actual complete child environment.
    Fingerprints contain no raw environment/credentials. Caller must keep
    inputs immutable under the workspace lock through configure/use.
    """
    ns = plain(namespace_root, directory=True)
    build, source = plain(build, directory=True), plain(source, directory=True)
    prefix = Path(prefix).absolute()
    if not build.is_relative_to(ns) or prefix.resolve() != prefix:
        raise ValueError("configure build/prefix path not canonical")
    if not source_revisions or not input_roots or not input_files:
        raise ValueError("incomplete configure provenance")
    return hash_json({
        "schema": 1, "contract": sha(Path(__file__).resolve()),
        "namespace": ns.as_posix(), "build": build.as_posix(),
        "source": source.as_posix(), "prefix": prefix.as_posix(),
        "argv": list(map(str, command)), "environment": dict(env),
        "revisions": dict(source_revisions), "source_bytes": tree_digest(source, source=True),
        "inputs": {k: tree_digest(p) for k, p in input_roots.items()},
        "files": {k: {"path": plain(p).as_posix(), "sha256": sha(plain(p))}
                  for k, p in input_files.items()},
    })

def _native_name(text):
    # MSYS configure writes /d/path for source_path; normalize drive spelling
    # and separator only, never substitute an old build root.
    m = re.match(r"^/([a-zA-Z])(?:/|$)(.*)$", text)
    if m and os.name == "nt":
        text = m[1] + ":/" + m[2]
    return Path(text).resolve(strict=False)

def inventory(build, source, prefix):
    build = plain(build, directory=True)
    result = {n: sha(plain(build / n)) for n in CONFIG_FILES}
    expected = {"source_path": Path(source).resolve(), "prefix": Path(prefix).resolve()}
    for filename, names in (
        ("ffbuild/config.sh", {"source_path": "source_path", "prefix": "prefix"}),
        ("ffbuild/config.mak", {"SRC_PATH": "source_path", "prefix": "prefix"}),
    ):
        cfg = (build/filename).read_text(encoding="utf-8")
        for name, field in names.items():
            records = re.findall(r"^" + name + r"=(.+)$", cfg, re.M)
            if len(records) != 1 or _native_name(records[0]) != expected[field]:
                raise ValueError(f"unexpected FFmpeg configured {name} in {filename}")
    # FFmpeg's out-of-tree configure creates this source link on MSYS2.
    link = build/"src"
    if not link.is_dir() or link.resolve(strict=True) != expected["source_path"]:
        raise ValueError("invalid FFmpeg source link")
    return result

def cache_hit(build, source, prefix, key):
    """True only for a complete matching config receipt in same build dir."""
    try:
        marker = plain(Path(build) / MARKER)
        receipt = json.loads(marker.read_text(encoding="utf-8"))
        return receipt == {"schema": 1, "fingerprint": key,
                           "build": Path(build).resolve().as_posix(),
                           "files": inventory(build, source, prefix)}
    except (OSError, ValueError, KeyError, TypeError):
        return False

def seal_config(build, source, prefix, key):
    """Call only after successful configure and a fresh fingerprint check."""
    build = plain(build, directory=True)
    marker = build / MARKER
    if marker.exists():
        plain(marker)
    receipt = {"schema": 1, "fingerprint": key, "build": build.as_posix(),
               "files": inventory(build, source, prefix)}
    temp = build / (MARKER + "." + uuid.uuid4().hex + ".tmp")
    with temp.open("x", encoding="utf-8") as f:
        json.dump(receipt, f, sort_keys=True)
        f.flush()
        os.fsync(f.fileno())
    os.replace(temp, marker)

@contextlib.contextmanager
def cache_lock(namespace_root):
    """Exclusive process lock; never delete a possibly-owned lock file."""
    root = plain(namespace_root, directory=True)
    lock = root / ".configure.lock"
    if lock.exists():
        plain(lock)
    with lock.open("a+b") as f:
        if not f.tell():
            f.write(b"\0")
            f.flush()
        f.seek(0)
        if os.name == "nt":
            import msvcrt
            msvcrt.locking(f.fileno(), msvcrt.LK_NBLCK, 1)
        else:
            import fcntl
            fcntl.flock(f.fileno(), fcntl.LOCK_EX | fcntl.LOCK_NB)
        try:
            yield
        finally:
            f.seek(0)
            if os.name == "nt":
                msvcrt.locking(f.fileno(), msvcrt.LK_UNLCK, 1)
            else:
                fcntl.flock(f.fileno(), fcntl.LOCK_UN)
