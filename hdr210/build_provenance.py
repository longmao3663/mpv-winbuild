"""Local Linux build provenance: source identities and exact artifact receipts.

These receipts are local build state, not release metadata or a signature.
They intentionally do not contain absolute source paths or Git remotes.
"""
import hashlib
import json
import os
from pathlib import Path
import stat
import subprocess
import tempfile

SCHEMA = 1


def sha256_file(path):
    with Path(path).open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def digest(value):
    return hashlib.sha256(json.dumps(value, sort_keys=True, separators=(",", ":"),
                                    ensure_ascii=True).encode("ascii")).hexdigest()


def _git(repo, *args):
    env = os.environ.copy()
    env["GIT_OPTIONAL_LOCKS"] = "0"
    return subprocess.check_output(["git", "-C", str(repo), *args], env=env)


def _entry(path):
    st = path.lstat()
    mode = stat.S_IMODE(st.st_mode)
    if stat.S_ISLNK(st.st_mode):
        target = os.readlink(path)
        result = {"kind": "symlink", "target": target, "mode": mode}
        # Library SONAME aliases must not hide a replaced external target.
        if path.is_file():
            result["target_sha256"] = sha256_file(path)
        return result
    if stat.S_ISREG(st.st_mode):
        return {"kind": "file", "sha256": sha256_file(path), "mode": mode}
    if stat.S_ISDIR(st.st_mode):
        return {"kind": "directory", "mode": mode}
    raise RuntimeError(f"Unsupported source/artifact file type: {path.name}")


def _repo_root(repo):
    repo = Path(repo).resolve(strict=True)
    top = Path(os.fsdecode(_git(repo, "rev-parse", "--show-toplevel").rstrip(b"\n"))).resolve()
    if top != repo:
        raise RuntimeError(f"Expected initialized Git checkout, not parent repository: {repo.name}")
    return repo


def _relative_path(rel):
    rel = Path(rel)
    if rel.is_absolute() or ".." in rel.parts or not rel.parts:
        raise RuntimeError("Invalid relative provenance path")
    return rel


def source_identity(repo, *, nested=(), allowed_untracked=None):
    """Capture HEAD, index/worktree diffs, all nonignored untracked contents,
    and nested checkout identities. Refuse absent/uninitialized gitlinks.
    allowed_untracked maps exact relative path to an approved SHA256; no
    arbitrary ignored/untracked file bypass is permitted.
    """
    repo = _repo_root(repo)
    # Git's normal diff deliberately trusts skip-worktree/assume-unchanged.
    # They are not compatible with claiming a complete source identity.
    if any(raw and (raw[:1].islower() or raw[:1] == b"S")
           for raw in _git(repo, "ls-files", "-v", "-z").split(b"\0")):
        raise RuntimeError("Skip-worktree/assume-unchanged source entries cannot be fingerprinted")
    head = _git(repo, "rev-parse", "HEAD").decode().strip()
    tree = _git(repo, "rev-parse", "HEAD^{tree}").decode().strip()
    staged = _git(repo, "diff", "--cached", "--binary", "--full-index",
                  "--no-ext-diff", "--no-textconv", "--ignore-submodules=dirty", "HEAD", "--")
    working = _git(repo, "diff", "--binary", "--full-index",
                   "--no-ext-diff", "--no-textconv", "--ignore-submodules=dirty", "--")
    untracked = {}
    approved = allowed_untracked or {}
    for raw in _git(repo, "ls-files", "-z", "--others", "--exclude-standard").split(b"\0"):
        if not raw:
            continue
        rel = os.fsdecode(raw)
        path = repo / _relative_path(rel)
        data = _entry(path)
        if (rel in approved and data.get("kind") == "file"
                and data.get("sha256") == approved[rel]):
            continue
        untracked[rel] = data

    # Index records are NUL-delimited. Include additions and changed gitlinks.
    declared = {}
    for raw in _git(repo, "ls-files", "--stage", "-z").split(b"\0"):
        if not raw:
            continue
        metadata, name = raw.split(b"\t", 1)
        mode, object_id, stage = metadata.split()
        if stage != b"0":
            raise RuntimeError("Unmerged Git index cannot identify build inputs")
        if mode == b"160000":
            declared[os.fsdecode(name)] = object_id.decode()

    extras = dict(nested) if isinstance(nested, dict) else {str(x): {} for x in nested}
    children = {}
    for name in sorted(set(declared) | set(extras)):
        path = repo / _relative_path(name)
        child = source_identity(path, **extras.get(name, {}))
        if name in declared:
            child["index_commit"] = declared[name]
        children[name] = child
    dirty = bool(staged or working or untracked or any(
        child["dirty"] or (name in declared and child["head"] != declared[name])
        for name, child in children.items()))
    identity = {"head": head, "tree": tree, "dirty": dirty,
                "staged_sha256": hashlib.sha256(staged).hexdigest(),
                "working_sha256": hashlib.sha256(working).hexdigest(),
                "untracked": untracked, "nested": children}
    identity["fingerprint"] = digest(identity)
    return identity


def collect_sources(repos, *, lp_submodules=()):
    """Capture the actual selected repositories, including common nested
    contracts. The mpv-vendored CivetWeb Meson wrapper is the only permitted
    generated untracked file, and only if byte-identical to the current mpv
    wrapper source.
    """
    result = {}
    for name, path in sorted(repos.items()):
        repo = Path(path)
        nested = {}
        if name == "libplacebo":
            for rel in lp_submodules:
                nested[str(rel)] = {}
        if name == "mpv":
            rel = "subprojects/cinema-civetweb"
            wrapper = repo / "subprojects/packagefiles/cinema-civetweb/meson.build"
            generated = repo / rel / "meson.build"
            if (not wrapper.is_file() or not generated.is_file() or generated.is_symlink()
                    or sha256_file(generated) != sha256_file(wrapper)):
                raise RuntimeError("CivetWeb wrapper missing or not byte-identical to selected mpv source")
            nested[rel] = {"allowed_untracked": {"meson.build": sha256_file(wrapper)}}
        result[name] = source_identity(repo, nested=nested)
    return result


def require_clean_sources(sources):
    dirty = sorted(name for name, ident in sources.items() if ident["dirty"])
    if dirty:
        raise RuntimeError("Dirty/untracked or mismatched submodule source inputs: " + ", ".join(dirty))


def inventory(root):
    """Exact relative file/dir inventory; do not traverse directory symlinks."""
    root = Path(root).resolve(strict=True)
    if not root.is_dir():
        raise RuntimeError("Receipt artifact root is not a directory")
    items = {}
    for directory, dirs, files in os.walk(root, followlinks=False):
        for name in sorted(dirs + files):
            path = Path(directory) / name
            items[path.relative_to(root).as_posix()] = _entry(path)
    return items


def write_receipt(path, *, profile, stage, sources, inputs, artifact_root):
    path = Path(path)
    artifact_root = Path(artifact_root).resolve(strict=True)
    if path.resolve().is_relative_to(artifact_root):
        raise RuntimeError("Receipt must live outside its inventoried artifact root")
    payload = {"schema": SCHEMA, "profile": profile, "stage": stage,
               "sources": sources, "inputs": inputs, "artifacts": inventory(artifact_root)}
    payload["receipt_sha256"] = digest(payload)
    path.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile(mode="w", dir=path.parent, delete=False,
                                     prefix=".receipt-", encoding="utf-8") as handle:
        temp_path = Path(handle.name)
        try:
            json.dump(payload, handle, sort_keys=True, indent=2, ensure_ascii=True)
            handle.write("\n")
            handle.flush()
            os.fsync(handle.fileno())
        except BaseException:
            temp_path.unlink(missing_ok=True)
            raise
    try:
        os.replace(temp_path, path)
    finally:
        temp_path.unlink(missing_ok=True)
    return payload


def verify_receipt(path, *, profile, stage, sources, inputs, artifact_root, require_clean=False):
    if require_clean:
        require_clean_sources(sources)
    try:
        payload = json.loads(Path(path).read_text(encoding="utf-8"))
    except (OSError, ValueError) as exc:
        raise RuntimeError(f"Missing or invalid {stage} build receipt; rebuild required") from exc
    expected = {"schema": SCHEMA, "profile": profile, "stage": stage,
                "sources": sources, "inputs": inputs, "artifacts": inventory(artifact_root)}
    expected["receipt_sha256"] = digest(expected)
    if not isinstance(payload, dict):
        raise RuntimeError(f"Invalid {stage} build receipt object; rebuild required")
    if payload != expected:
        mismatches = sorted(k for k in set(payload) | set(expected)
                            if k != "receipt_sha256" and payload.get(k) != expected.get(k))
        raise RuntimeError(f"{stage} build receipt mismatch ({', '.join(mismatches) or 'receipt hash'}); rebuild required")
    return payload
