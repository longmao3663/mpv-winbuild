#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Unified Linux x86_64 CB1/native/HDR210 builder (qa / full), standalone stager, P4 cache/budget, and publish gate."""
import argparse
from contextlib import contextmanager
import fcntl
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import time

sys.dont_write_bytecode = True

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import build_provenance as provenance
import build_receipts as receipts
from flutter_cache import switch_linux_profile
spec = importlib.util.spec_from_file_location("native_build", HERE / "build-dv-linux.py")
native = importlib.util.module_from_spec(spec)
spec.loader.exec_module(native)


def load_profile_lock(profile: str):
    lock_name = "cb1-full.lock.json" if profile == "full" else "cb1-development.lock.json"
    lock_path = HERE / lock_name
    lock = json.loads(lock_path.read_text(encoding="utf-8"))
    ff_rel = lock["integration"].get(
        "ffmpeg_profile_path",
        "dv-qa/ffmpeg-full-profile.json" if profile == "full" else "dv-qa/ffmpeg-profile.json",
    )
    ff_profile_path = HERE / ff_rel
    if hashlib.sha256(ff_profile_path.read_bytes()).hexdigest() != lock["integration"]["ffmpeg_profile_sha256"]:
        raise RuntimeError(f"{profile} FFmpeg build options do not match locked profile")
    ff_options = json.loads(ff_profile_path.read_text(encoding="utf-8"))["ffmpeg_options"]
    return lock_path, lock, ff_options


def run(*argv, env=None, cwd=None):
    return native.run(argv, env=env, cwd=cwd)


def run_capture(*argv, env=None, cwd=None):
    proc = subprocess.run(
        [str(a) for a in argv], env=env, cwd=cwd, text=True,
        stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
    )
    if proc.stdout:
        sys.stdout.write(proc.stdout)
        sys.stdout.flush()
    if proc.returncode != 0:
        raise subprocess.CalledProcessError(proc.returncode, [str(a) for a in argv], output=proc.stdout)
    return proc.stdout


def prepend_env_paths(env, key, paths):
    existing = [p for p in env.get(key, "").split(os.pathsep) if p]
    ordered = []
    for item in [str(p) for p in paths if p] + existing:
        if item not in ordered:
            ordered.append(item)
    env[key] = os.pathsep.join(ordered)


def first_existing(*candidates):
    for candidate in candidates:
        if candidate and Path(candidate).exists():
            return Path(candidate).resolve(strict=True)
    return None


def clean_loader_env(base_env=None):
    env = dict(os.environ if base_env is None else base_env)
    for key in ("LD_LIBRARY_PATH", "LD_PRELOAD", "LIBMPV_LIBRARY_PATH"):
        env.pop(key, None)
    env["LC_ALL"] = "C"
    return env


def host_memory_gib() -> float:
    try:
        for line in Path("/proc/meminfo").read_text(encoding="utf-8").splitlines():
            if line.startswith("MemTotal:"):
                kb = int(line.split()[1])
                return kb / (1024.0 * 1024.0)
    except OSError:
        pass
    return 8.0


def resolve_global_jobs(requested: int | None) -> tuple[int, int, float]:
    cpus = os.cpu_count() or 2
    mem_gib = host_memory_gib()
    mem_cap = max(1, int(mem_gib // 3))
    auto_jobs = max(1, min(cpus, mem_cap))
    if requested is None or requested <= 0:
        return auto_jobs, cpus, mem_gib
    if requested > cpus * 2:
        raise ValueError(f"--jobs {requested} exceeds safe host cap for {cpus} CPUs")
    return requested, cpus, mem_gib


def sha256_file(path: Path) -> str:
    with path.open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def fingerprint_paths(paths: list[Path], base: Path | None = None) -> str:
    h = hashlib.sha256()
    for p in sorted(paths):
        if not p.is_file():
            continue
        rel = p.relative_to(base).as_posix() if base and p.is_relative_to(base) else str(p)
        h.update(rel.encode("utf-8"))
        h.update(b"\0")
        h.update(sha256_file(p).encode("ascii"))
        h.update(b"\n")
    return h.hexdigest()


def fingerprint_dir(directory: Path, *, patterns=("*",)) -> str:
    if not directory.is_dir():
        return "missing"
    files = set()
    for pat in patterns:
        for p in directory.rglob(pat):
            if p.is_file() and not p.is_symlink():
                files.add(p)
    return fingerprint_paths(sorted(files), base=directory)


def git_source_fingerprint(repo: Path, submodules: dict | None = None) -> dict:
    if submodules and "subprojects/cinema-civetweb" in submodules:
        return provenance.collect_sources({"mpv": repo})["mpv"]
    return provenance.source_identity(repo, nested=tuple(submodules or ()))

def tool_fingerprint(binary: str | Path | None) -> str:
    if not binary:
        return "none"
    p = Path(binary)
    if not p.is_absolute():
        found = shutil.which(str(binary))
        if not found:
            return f"missing:{binary}"
        p = Path(found)
    resolved = p.resolve()
    if resolved.is_file():
        return f"{resolved}:{sha256_file(resolved)}"
    return f"missing:{binary}"


def compute_key(payload: dict) -> str:
    blob = json.dumps(payload, sort_keys=True, separators=(",", ":")).encode("utf-8")
    return hashlib.sha256(blob).hexdigest()


def read_key(path: Path) -> str | None:
    return path.read_text(encoding="utf-8").strip() if path.is_file() else None


def write_key(path: Path, key: str):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(key + "\n", encoding="utf-8")


TASK_NAME_RE = re.compile(r"^[a-z0-9][a-z0-9._-]{0,31}$")
RESERVED_TASK_NAMES = {"baseline", "all", "qa", "full", "tasks", "dist"}


@contextmanager
def acquire_build_lock(root: Path, label: str, *, no_wait: bool = False):
    lock_file = root / "out/linux-x64/.build.lock"
    lock_file.parent.mkdir(parents=True, exist_ok=True)
    fp = lock_file.open("a+", encoding="utf-8")
    try:
        try:
            fcntl.flock(fp.fileno(), fcntl.LOCK_EX | fcntl.LOCK_NB)
        except BlockingIOError:
            if no_wait:
                raise RuntimeError(f"Another build holds {lock_file}; retry later or omit --no-wait")
            print(f"[queue] waiting for active build lock ({lock_file})...", flush=True)
            fcntl.flock(fp.fileno(), fcntl.LOCK_EX)
        fp.seek(0)
        fp.truncate()
        fp.write(f"pid={os.getpid()} target={label} ts={int(time.time())}\n")
        fp.flush()
        yield lock_file
    finally:
        try:
            fcntl.flock(fp.fileno(), fcntl.LOCK_UN)
        finally:
            fp.close()


def validate_task_name(name: str) -> str:
    if not TASK_NAME_RE.fullmatch(name) or name in RESERVED_TASK_NAMES:
        raise ValueError(
            f"Invalid task name '{name}': must match ^[a-z0-9][a-z0-9._-]{{0,31}}$ "
            f"and not be reserved ({sorted(RESERVED_TASK_NAMES)})"
        )
    return name


def repo_pin_revision(repo: Path, *, name=None, lp_submodules=()) -> str:
    identity = provenance.collect_sources({name or "source": repo},
                                          lp_submodules=lp_submodules)[name or "source"]
    return identity["head"] if not identity["dirty"] else f"{identity['head']}-dirty-{identity['fingerprint']}"

def canonical_path(root: Path, path: Path) -> Path:
    """Check lexical containment and every path component before writes."""
    if not path.is_relative_to(root) or ".." in path.relative_to(root).parts:
        raise RuntimeError(f"Path escapes workspace: {path}")
    for item in (path, *path.parents):
        if item == root:
            break
        if item.is_symlink():
            raise RuntimeError(f"Symlink not allowed in build path: {item}")
    return path


def validate_output_paths(root: Path, output: Path):
    canonical_path(root, output)
    for rel in ("build", "prefix", "receipts", "receipts/components", "quarantine",
                "stage", "stage/embedded", "stage/native", "stage/standalone",
                "app", "pinned-src", "app-src", "tmp", "flutter-home", "task-contract.json"):
        canonical_path(root, output / rel)
    for comp in receipts.COMPONENTS:
        for rel in (f"build/{comp}", f"prefix/{comp}", f"receipts/components/{comp}.json"):
            canonical_path(root, output / rel)


def ensure_nested_repo(src, dst, rev, root, *, allowed_untracked=None):
    canonical_path(root, dst)
    if (dst / ".git").exists():
        identity = provenance.source_identity(dst, allowed_untracked=allowed_untracked)
        if identity["head"] != rev or identity["dirty"]:
            raise RuntimeError(f"Existing nested source is changed; retain for inspection: {dst}")
        return
    if dst.exists():
        if not dst.is_dir() or any(dst.iterdir()):
            raise RuntimeError(f"Existing nested directory is not empty; retain: {dst}")
        dst.rmdir()
    dst.parent.mkdir(parents=True, exist_ok=True)
    run("git", "clone", "--no-checkout", "--local", src, dst)
    run("git", "-C", dst, "checkout", "--detach", rev)


def hydrate_repo_worktree(kind: str, base_repo: Path, dst: Path, root: Path, lock: dict):
    """Offline hydrate only missing components; never discard an existing clone."""
    canonical_path(root, dst)
    if kind == "libplacebo":
        for sub_rel, rev in lock["libplacebo_submodules"].items():
            ensure_nested_repo((base_repo / sub_rel).resolve(strict=True),
                               dst / sub_rel, rev, root)
    elif kind == "mpv":
        rel = "subprojects/cinema-civetweb"
        civet_dst = dst / rel
        wrapper = dst / "subprojects/packagefiles/cinema-civetweb/meson.build"
        ensure_nested_repo((base_repo / rel).resolve(strict=True), civet_dst,
                           lock["integration"]["civetweb"], root,
                           allowed_untracked={"meson.build": sha256_file(wrapper)})
        generated = canonical_path(root, civet_dst / "meson.build")
        if generated.exists():
            if generated.read_bytes() != wrapper.read_bytes():
                raise RuntimeError("Existing CivetWeb wrapper differs; retain for inspection")
        else:
            shutil.copy2(wrapper, generated)
    elif kind == "yuplayer":
        mimalloc_src = root / "deps/offline-archives/mimalloc-2.1.2.tar.gz"
        if mimalloc_src.is_file():
            mimalloc_dst = canonical_path(root, dst / "build/linux/x64/release/mimalloc-2.1.2.tar.gz")
            if not mimalloc_dst.is_file() or mimalloc_dst.stat().st_size != mimalloc_src.stat().st_size:
                mimalloc_dst.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(mimalloc_src, mimalloc_dst)


def generated_dart_matches(dst: Path, root: Path) -> bool:
    """Allow only the exact generated prior task contract, never a user edit."""
    rel = "lib/services/player/linux_cb1_contract.g.dart"
    prior = canonical_path(root, dst.parent / "task-contract.json")
    if not prior.is_file():
        return False
    status = native.out("git", "-C", dst, "status", "--porcelain", "--untracked-files=all")
    if status.strip() != f"M {rel}" or native.out("git", "-C", dst, "diff", "--cached", "--name-only"):
        return False
    data = json.loads(prior.read_text())
    profile = data.get("profile")
    if profile not in ("qa", "full") or data.get("dev_task") != dst.parent.name:
        return False
    with tempfile.TemporaryDirectory(prefix="yu-dart-check-") as tmp:
        expected = Path(tmp) / "contract.dart"
        run("python3", "-B", dst/"scripts/linux/cb1_contract.py", "generate",
            "--profile", profile, "--task-contract", prior, "--output", expected)
        return expected.read_bytes() == (dst / rel).read_bytes()


def ensure_detached_worktree(base_repo: Path, dst: Path, revision: str, *,
                             kind: str, root: Path, lock: dict) -> Path:
    """Create or verify detached source; never replace an existing checkout."""
    base_repo = base_repo.resolve(strict=True)
    canonical_path(root, dst)
    if dst.exists():
        if not (dst / ".git").is_file() or (dst / ".git").is_symlink():
            raise RuntimeError(f"Existing source is not a linked worktree; retain: {dst}")
        if (Path(native.out("git", "-C", dst, "rev-parse", "--show-toplevel")).resolve() != dst
                or native.out("git", "-C", dst, "rev-parse", "--path-format=absolute", "--git-common-dir")
                != native.out("git", "-C", base_repo, "rev-parse", "--path-format=absolute", "--git-common-dir")
                or native.out("git", "-C", dst, "rev-parse", "HEAD") != revision
                or native.out("git", "-C", dst, "branch", "--show-current")):
            raise RuntimeError(f"Existing pinned source differs; retain: {dst}")
        hydrate_repo_worktree(kind, base_repo, dst, root, lock)
        name = "hdr210-gpu" if kind == "hdr210" else kind
        identity = provenance.collect_sources({name: dst}, lp_submodules=lock["libplacebo_submodules"])[name]
        if identity["dirty"] and not (kind == "yuplayer" and generated_dart_matches(dst, root)):
            raise RuntimeError(f"Existing pinned source is dirty; retain: {dst}")
        return dst
    dst.parent.mkdir(parents=True, exist_ok=True)
    run("git", "-C", base_repo, "worktree", "add", "--detach", dst, revision)
    hydrate_repo_worktree(kind, base_repo, dst, root, lock)
    return dst


def _baseline_prefix_sentinel(baseline_out: Path, comp: str, lock: dict) -> bool:
    p = baseline_out / "prefix" / comp
    if comp == "ffmpeg":
        return (p / "bin/ffprobe").is_file() and (p / "lib/libavcodec.so.63").is_file()
    if comp == "libplacebo":
        return (p / "lib" / lock["runtime"]["libplacebo_soname"]).is_file()
    if comp == "cb1":
        return (p / "lib/pkgconfig/dvbridge-core.pc").is_file() and (p / "lib/libdvbridge_core.a").is_file()
    if comp == "hdr210":
        return (p / "lib/libmadvr.so").is_file()
    if comp == "mpv-native":
        return (p / "bin/mpv").is_file()
    if comp == "mpv-embedded":
        return (p / "lib/libmpv.so.2").is_file()
    return False


def load_workspace_manifest(root: Path, task_name: str) -> tuple[Path, dict]:
    validate_task_name(task_name)
    ws_path = canonical_path(root, root / "worktrees" / task_name / "workspace.json")
    if not ws_path.is_file():
        raise RuntimeError(f"Task workspace manifest not found: {ws_path}")
    data = json.loads(ws_path.read_text(encoding="utf-8"))
    if data.get("schema") != 1 or data.get("task") != task_name:
        raise RuntimeError(f"Invalid task workspace manifest: {ws_path}")
    return ws_path, data


def resolve_private_source(root, explicit, workspace=None):
    """Private source authorization lives in local workspace state, never a public lock."""
    if explicit:
        return Path(explicit).resolve(strict=True)
    if workspace and workspace.get("private_base_source"):
        return Path(workspace["private_base_source"]).resolve(strict=True)
    marker = root / "out/linux-x64/.private-source.json"
    if marker.is_file():
        data = json.loads(marker.read_text())
        return Path(data["path"]).resolve(strict=True)
    return None


def default_build_options():
    return {"ccache": "auto", "shader_cache": True, "external_inputs": {}}


def publish_source_paths(root, src, hdr_src, app_dir):
    if hdr_src is None:
        raise RuntimeError("Pass --hdr210-src <authorized source> before issuing provenance")
    return dict(src, **{"hdr210-gpu": hdr_src, "mpv-winbuild": HERE.parent, "yuplayer": app_dir})


def verify_private_pin(app_dir, hdr_src, *, task=False):
    if task:
        return
    expected = json.loads((app_dir / "scripts/linux/cb1-private-sdk.lock.json").read_text())["hdr210"]
    actual = provenance.source_identity(hdr_src)
    if actual["head"] != expected["revision"] or actual["tree"] != expected["tree"] or actual["dirty"]:
        raise RuntimeError("Private HDR210 source does not match the authorized clean application lock")


def verify_stage_receipts(out_dir, paths, prefixes, profile, common, lock, *, task=None):
    all_src = receipts.sdk_sources(paths, lock["libplacebo_submodules"])
    stage_inputs = receipts.sdk_inputs(common, prefixes, task=task, app_dir=paths["yuplayer"])
    for mode in ("embedded", "native"):
        provenance.verify_receipt(out_dir / "receipts" / (mode + ".json"),
            profile=profile, stage=mode, sources=all_src, inputs=stage_inputs,
            artifact_root=out_dir / "stage" / mode)


def resolve_task_context(root: Path, profile: str, task_name: str, lock: dict, *,
                         hdr210_src: Path | None = None, materialize: bool = True,
                         reconfigure: bool = False, common_inputs=None) -> dict:
    """Resolve layered source paths, DAG rebuild plan, and baseline prefix reuse for a dev task."""
    ws_path, ws = load_workspace_manifest(root, task_name)
    baseline_out = canonical_path(root, root / "out/linux-x64" / profile)
    task_out = canonical_path(root, baseline_out / "tasks" / task_name)
    validate_output_paths(root, baseline_out)
    validate_output_paths(root, task_out)
    base_revs = ws.get("base_revisions", {})
    priv_revs = ws.get("private_base_revisions", {})
    overrides = ws.get("overrides", {})
    priv_overrides = ws.get("private_overrides", {})

    src = {}
    overridden = {}
    drifted = {}
    hdr210_src = resolve_private_source(root, hdr210_src, ws)
    if common_inputs is None:
        common_inputs = receipts.workspace_inputs(root, profile=profile,
                                                   lock_path=load_profile_lock(profile)[0],
                                                   options=default_build_options())
    # Source manifest is local data, never a license to install into an
    # arbitrary path. Verify exact task worktree location and common repository.
    for name, rel in {**overrides, **priv_overrides}.items():
        expected = root / "worktrees" / task_name / name
        actual = root / rel
        if actual.absolute() != expected.absolute() or actual.resolve() != expected.absolute():
            raise RuntimeError("Invalid task repository path")
        if name == "hdr210":
            base = hdr210_src
        elif name in lock["source"]:
            base = root / lock["source"][name]["path"]
        elif name in ("yuplayer", "mpv-winbuild"):
            base = root / "src" / name
        else:
            raise RuntimeError("Unknown task repository")
        if not base:
            raise RuntimeError("Private source base must be explicitly authorized")
        for checkout in (actual, base):
            if Path(native.out("git", "-C", checkout, "rev-parse", "--show-toplevel")).resolve() != checkout.resolve():
                raise RuntimeError("Task override is not a Git worktree root")
        if native.out("git", "-C", actual, "rev-parse", "--path-format=absolute", "--git-common-dir") != native.out(
                "git", "-C", base, "rev-parse", "--path-format=absolute", "--git-common-dir"):
            raise RuntimeError("Task override does not belong to canonical Git repository")
    selected_builder = root / overrides.get("mpv-winbuild", "src/mpv-winbuild")
    if canonical_path(root, selected_builder) != HERE.parent:
        raise RuntimeError("Invoke the selected task's mpv-winbuild/build.py, not the baseline builder")
    for repo in ("ffmpeg", "libplacebo", "cb1", "mpv"):
        base_repo = (root / lock["source"][repo]["path"]).resolve(strict=True)
        expected_rev = base_revs.get(repo, lock["source"][repo]["revision"])
        if repo in overrides:
            src[repo] = (root / overrides[repo]).resolve(strict=True)
            overridden[repo] = True
            drifted[repo] = False
        else:
            overridden[repo] = False
            cur_head = native.out("git", "-C", base_repo, "rev-parse", "HEAD")
            cur_dirty = provenance.collect_sources({repo: base_repo}, lp_submodules=lock["libplacebo_submodules"])[repo]["dirty"]
            if cur_head == expected_rev and not cur_dirty:
                src[repo] = base_repo
                drifted[repo] = expected_rev != lock["source"][repo]["revision"]
            else:
                pinned = task_out / "pinned-src" / repo
                if materialize:
                    ensure_detached_worktree(base_repo, pinned, expected_rev, kind=repo, root=root, lock=lock)
                src[repo] = pinned
                drifted[repo] = True

    # External private HDR210 source (never hardcoded in public code)
    if "hdr210" in priv_overrides:
        eff_hdr_src = (root / priv_overrides["hdr210"]).resolve(strict=True)
        overridden["hdr210"] = True
        drifted["hdr210"] = False
    else:
        overridden["hdr210"] = False
        drifted["hdr210"] = False
        eff_hdr_src = hdr210_src.resolve(strict=True) if hdr210_src else None
        if eff_hdr_src and priv_revs.get("hdr210"):
            expected_hdr = priv_revs["hdr210"]
            cur_head = native.out("git", "-C", eff_hdr_src, "rev-parse", "HEAD")
            cur_dirty = provenance.source_identity(eff_hdr_src)["dirty"]
            if cur_head != expected_hdr or cur_dirty:
                pinned_hdr = task_out / "pinned-src/hdr210"
                if materialize:
                    ensure_detached_worktree(eff_hdr_src, pinned_hdr, expected_hdr, kind="hdr210", root=root, lock=lock)
                eff_hdr_src = pinned_hdr
                drifted["hdr210"] = True

    # Application repo (yuplayer): never write into baseline src/yuplayer
    if "yuplayer" in overrides:
        app_src = (root / overrides["yuplayer"]).resolve(strict=True)
        overridden["yuplayer"] = True
    else:
        app_src = task_out / "app-src"
        overridden["yuplayer"] = False

    reuse_paths = dict(src, **{"mpv-winbuild": HERE.parent})
    if eff_hdr_src:
        reuse_paths["hdr210-gpu"] = eff_hdr_src
    baseline_prefixes = {name: baseline_out / "prefix" / name for name in receipts.COMPONENTS}

    def can_reuse(comp: str, repo_key: str) -> bool:
        if reconfigure or overridden[repo_key] or drifted[repo_key]:
            return False
        if not _baseline_prefix_sentinel(baseline_out, comp, lock):
            return False
        if repo_key in lock["source"]:
            if base_revs.get(repo_key, lock["source"][repo_key]["revision"]) != lock["source"][repo_key]["revision"]:
                return False
        try:
            receipts.verify_component(baseline_out, comp, profile=profile,
                common=common_inputs, paths=reuse_paths, prefixes=baseline_prefixes,
                lp_submodules=lock["libplacebo_submodules"])
            return True
        except (RuntimeError, OSError, KeyError, subprocess.CalledProcessError):
            return False

    rebuild = {}
    rebuild["ffmpeg"] = not can_reuse("ffmpeg", "ffmpeg")
    rebuild["libplacebo"] = not can_reuse("libplacebo", "libplacebo")
    rebuild["cb1"] = rebuild["ffmpeg"] or rebuild["libplacebo"] or not can_reuse("cb1", "cb1")
    rebuild["hdr210"] = rebuild["libplacebo"] or not can_reuse("hdr210", "hdr210")
    any_dep = rebuild["ffmpeg"] or rebuild["libplacebo"] or rebuild["cb1"] or rebuild["hdr210"]
    rebuild["mpv-native"] = any_dep or not can_reuse("mpv-native", "mpv")
    rebuild["mpv-embedded"] = any_dep or not can_reuse("mpv-embedded", "mpv")

    engine_changed = any(rebuild.values())
    baseline_stage_ok = False
    if not engine_changed:
        try:
            baseline_paths = dict(reuse_paths, yuplayer=app_src if overridden["yuplayer"] else root/"src/yuplayer")
            verify_stage_receipts(baseline_out, baseline_paths, baseline_prefixes,
                                  profile, common_inputs, lock)
            baseline_stage_ok = True
        except (OSError, RuntimeError, KeyError, subprocess.CalledProcessError):
            pass
    reuse_baseline_stage = not engine_changed and baseline_stage_ok
    # An unqualified/missing stage requires task-qualified re-staging even
    # when all engine prefixes pass their respective receipts.
    engine_changed = engine_changed or not reuse_baseline_stage

    prefixes = {}
    for comp in ("ffmpeg", "libplacebo", "cb1", "hdr210", "mpv-native", "mpv-embedded"):
        prefixes[comp] = (task_out / "prefix" / comp) if rebuild[comp] else (baseline_out / "prefix" / comp)

    return {
        "task": task_name,
        "profile": profile,
        "workspace_path": ws_path,
        "workspace": ws,
        "baseline_out": baseline_out,
        "task_out": task_out,
        "src": src,
        "hdr210_src": eff_hdr_src,
        "app_src": app_src,
        "overridden": overridden,
        "drifted": drifted,
        "rebuild": rebuild,
        "engine_changed": engine_changed,
        "reuse_baseline_stage": reuse_baseline_stage,
        "prefixes": prefixes,
        "stage_root": (baseline_out / "stage") if reuse_baseline_stage else (task_out / "stage"),
        "task_contract_path": (task_out / "task-contract.json") if engine_changed else None,
    }


def write_task_contract(task_ctx: dict, lock: dict) -> Path:
    """Emit non-publishable dev task contract JSON with real HEAD + dirty fingerprints."""
    task_out = task_ctx["task_out"]
    task_out.mkdir(parents=True, exist_ok=True)
    integ = lock["integration"]
    src = task_ctx["src"]
    hdr_src = task_ctx["hdr210_src"]

    if hdr_src and (hdr_src / ".git").exists():
        hdr_pin = repo_pin_revision(hdr_src)
    else:
        base_emb_json = task_ctx["baseline_out"] / "stage/embedded/fly-perf-mpv.json"
        if base_emb_json.is_file():
            hdr_pin = json.loads(base_emb_json.read_text(encoding="utf-8"))["hdr210-gpu"]
        else:
            raise RuntimeError("Cannot determine hdr210 pin without --hdr210-src or baseline stage/embedded")

    mpv_remote = src["mpv"] / "player/hdr210_remote"
    asset_sha256 = {
        name: sha256_file(mpv_remote / name)
        for name in ("hdr210.lua", "menu.json", "hdr210_profiles.lua", "hdr210_remote.lua")
    }
    pins = {
        "profile": integ["profile"],
        "codec_profile": integ["codec_profile"],
        "mpv-src": repo_pin_revision(src["mpv"], name="mpv"),
        "hdr210-gpu": hdr_pin,
        "libplacebo": integ["libplacebo_version"],
        "libplacebo-src": repo_pin_revision(src["libplacebo"], name="libplacebo", lp_submodules=lock["libplacebo_submodules"]),
        "ffmpeg": repo_pin_revision(src["ffmpeg"]),
        "cb1": repo_pin_revision(src["cb1"]),
        "dev_task": task_ctx["task"],
        "publishable": "false",
    }
    pins["contract_sha256"] = compute_key({"pins": pins, "asset_sha256": asset_sha256})

    sources_map = {k: str(v) for k, v in src.items()}
    if hdr_src:
        sources_map["hdr210-gpu"] = str(hdr_src)

    payload = {
        "schema": 1,
        "dev_task": task_ctx["task"],
        "publishable": False,
        "profile": task_ctx["profile"],
        "pins": pins,
        "asset_sha256": asset_sha256,
        "sources": sources_map,
        "prefixes": {k: str(v) for k, v in task_ctx["prefixes"].items()},
    }
    out_path = task_out / "task-contract.json"
    out_path.write_text(json.dumps(payload, indent=2, sort_keys=True) + "\n", encoding="utf-8")
    return out_path


def configure_ccache(root: Path, mode: str, env: dict) -> tuple[Path | None, str]:
    cache_dir = root / "out/linux-x64/.cache/ccache"
    ccache_bin = first_existing(
        root / "deps/toolchains/host-tools/bin/ccache",
        shutil.which("ccache"),
    )
    if mode == "off":
        return None, "disabled"
    if not ccache_bin:
        if mode == "on":
            raise RuntimeError("--ccache=on requested, but ccache was not found on PATH or deps/toolchains/host-tools/bin")
        return None, "unavailable"
    cache_dir.mkdir(parents=True, exist_ok=True)
    env["CCACHE_DIR"] = str(cache_dir)
    env["CCACHE_COMPILERCHECK"] = "content"
    env["CCACHE_SLOPPINESS"] = "none"
    env["CCACHE_COMPRESS"] = "1"
    return ccache_bin, f"enabled ({ccache_bin})"


def check_source(root, lock):
    src = {}
    for name, info in lock["source"].items():
        if not info.get("revision"):
            raise RuntimeError(f"unqualified revision: {name}")
        repo = root / info["path"]
        native.verify_git(repo, info["revision"])
        if "tree" in info and native.out("git", "-C", repo, "rev-parse", "HEAD^{tree}") != info["tree"]:
            raise RuntimeError(f"{name}: source tree mismatch")
        src[name] = repo
    for path, rev in lock["libplacebo_submodules"].items():
        native.verify_git(src["libplacebo"] / path, rev)
    return src


def configure_engine_env(root, out_dir, ff, lp, core, hdr, rpath_link):
    env = os.environ.copy()
    tc = root / "deps/toolchains"
    tmp_dir = out_dir / "tmp"
    tmp_dir.mkdir(parents=True, exist_ok=True)
    env["TMPDIR"] = str(tmp_dir)
    prepend_env_paths(env, "PATH", [
        ff / "bin",
        first_existing(tc / "host-tools/bin"),
        first_existing(root / "deps/sysroot/usr/bin"),
        first_existing(tc / "mpv/sysroot/usr/bin"),
        first_existing(tc / "wayland/bin"),
        first_existing(Path.home() / ".local/bin"),
    ])
    prepend_env_paths(env, "PKG_CONFIG_PATH", [
        core / "lib/pkgconfig",
        lp / "lib/pkgconfig",
        ff / "lib/pkgconfig",
        first_existing(tc / "gles/pc"),
        first_existing(root / "deps/pc"),
        first_existing(tc / "mpv/pc"),
        first_existing(tc / "wayland/lib/pkgconfig"),
        first_existing(tc / "wayland/share/pkgconfig"),
    ])
    prepend_env_paths(env, "LD_LIBRARY_PATH", [
        hdr / "lib" if hdr else None,
        lp / "lib",
        ff / "lib",
        first_existing(tc / "mpv/sysroot/usr/lib/x86_64-linux-gnu"),
        first_existing(tc / "wayland/lib"),
        first_existing(tc / "display-info/usr/lib/x86_64-linux-gnu"),
    ])
    if rpath_link:
        linkdir = rpath_link.resolve(strict=True)
        env["LDFLAGS"] = f"-Wl,-rpath-link,{linkdir} " + env.get("LDFLAGS", "")
    # Keep git short-hash formatting deterministic across partial/shallow/full clones.
    env["GIT_CONFIG_COUNT"] = "1"
    env["GIT_CONFIG_KEY_0"] = "core.abbrev"
    env["GIT_CONFIG_VALUE_0"] = "10"
    return env


def build_ffmpeg(src_ff, build_dir, prefix, vk_headers, ff_options, jobs, env, *,
                 sysroot=None, ccache_bin=None, reconfigure=False):
    t0 = time.monotonic()
    build_dir.mkdir(parents=True, exist_ok=True)
    extra_cflags = [f"-I{vk_headers}"]
    extra_ldflags = []
    if sysroot:
        inc = sysroot / "usr/include"
        lib = sysroot / "usr/lib/x86_64-linux-gnu"
        if inc.is_dir():
            extra_cflags.append(f"-I{inc}")
        if lib.is_dir():
            extra_ldflags.append(f"-L{lib}")

    cfg_key = compute_key({
        "receipt_key": env.get("YU_COMPONENT_BUILD_KEY", ""),
        "stage": "ffmpeg",
        "source": git_source_fingerprint(src_ff),
        "prefix": str(prefix),
        "options": ff_options,
        "extra_cflags": extra_cflags,
        "extra_ldflags": extra_ldflags,
        "vk_headers": fingerprint_dir(vk_headers, patterns=("*.h",)),
        "cc": tool_fingerprint("gcc"),
        "nasm": tool_fingerprint(shutil.which("nasm", path=env["PATH"])),
        "ccache": tool_fingerprint(ccache_bin),
        "git_abbrev": env.get("GIT_CONFIG_VALUE_0", ""),
    })
    key_file = build_dir / ".yu-configure.key"
    install_key_file = prefix / ".yu-install.key"

    need_configure = reconfigure or not (build_dir / "ffbuild/config.mak").is_file() or read_key(key_file) != cfg_key
    if need_configure:
        args = [src_ff / "configure", f"--prefix={prefix}", *ff_options,
                f"--extra-cflags={' '.join(extra_cflags)}"]
        if extra_ldflags:
            args.append(f"--extra-ldflags={' '.join(extra_ldflags)}")
        if ccache_bin:
            args.extend([f"--cc={ccache_bin} gcc", f"--cxx={ccache_bin} g++"])
        run(*args, cwd=build_dir, env=env)
        write_key(key_file, cfg_key)
        install_key_file.unlink(missing_ok=True)
    else:
        print(f"[p4-skip] ffmpeg configure unchanged (key={cfg_key[:12]})")

    if not need_configure and read_key(install_key_file) == cfg_key and (prefix / "bin/ffprobe").is_file():
        probe = subprocess.run(["make", "-q", "all"], cwd=build_dir, env=env)
        if probe.returncode == 0:
            print(f"[p4-skip] ffmpeg build/install up-to-date ({time.monotonic() - t0:.2f}s)")
            return

    run("make", f"-j{jobs}", cwd=build_dir, env=env)
    run("make", "install", cwd=build_dir, env=env)
    write_key(install_key_file, cfg_key)
    print(f"[timing] ffmpeg stage completed in {time.monotonic() - t0:.2f}s")


def meson_incremental(source, build_dir, prefix, opts, env, jobs, *,
                      cfg_key: str, ccache_bin=None, reconfigure=False, clearcache=False):
    t0 = time.monotonic()
    m_env = env.copy()
    if ccache_bin:
        m_env["CC"] = f"{ccache_bin} gcc"
        m_env["CXX"] = f"{ccache_bin} g++"
    key_file = build_dir / ".yu-configure.key"
    install_key_file = prefix / ".yu-install.key"
    has_coredata = (build_dir / "meson-private/coredata.dat").is_file()
    need_setup = reconfigure or not has_coredata or read_key(key_file) != cfg_key

    if need_setup:
        args = ["meson", "setup", build_dir, source, "--prefix", prefix, "--libdir", "lib",
                "--buildtype=release", "--wrap-mode=nodownload", *opts]
        if has_coredata:
            args.insert(2, "--reconfigure")
            if clearcache:
                args.insert(3, "--clearcache")
        run(*args, env=m_env)
        write_key(key_file, cfg_key)
        install_key_file.unlink(missing_ok=True)
    else:
        print(f"[p4-skip] {build_dir.name} meson setup unchanged (key={cfg_key[:12]})")

    ninja_out = run_capture("ninja", "-C", build_dir, f"-j{jobs}", env=m_env)
    no_work = "ninja: no work to do." in ninja_out
    if no_work and not need_setup and read_key(install_key_file) == cfg_key:
        print(f"[p4-skip] {build_dir.name} build/install up-to-date ({time.monotonic() - t0:.2f}s)")
        return
    run("meson", "install", "-C", build_dir, "--no-rebuild", env=m_env)
    write_key(install_key_file, cfg_key)
    print(f"[timing] {build_dir.name} stage completed in {time.monotonic() - t0:.2f}s")


def build_libplacebo(src_lp, build_dir, prefix, vk_headers, vulkan_sdk, compiler_sdk, submodules, jobs, env, *,
                     ccache_bin=None, reconfigure=False):
    lp_env = env.copy()
    opts = [
        "-Dvulkan=enabled", "-Dvk-proc-addr=enabled", "-Dopengl=enabled",
        "-Dd3d11=disabled", "-Dlcms=enabled", "-Ddovi=enabled", "-Dlibdovi=disabled",
        "-Dglslang=enabled", "-Dshaderc=disabled", "-Dunwind=disabled",
        "-Dxxhash=disabled", "-Ddemos=false", "-Dtests=true", "-Dprefer_static=false",
    ]
    if vulkan_sdk:
        opts.append(f"-Dvulkan-sdk={vulkan_sdk.resolve(strict=True)}")
    cflags = f"-I{vk_headers}"
    if compiler_sdk:
        sdk = compiler_sdk.resolve(strict=True)
        cflags += f" -I{(sdk / 'usr/include').resolve(strict=True)}"
        libdir = (sdk / "usr/lib/x86_64-linux-gnu").resolve(strict=True)
        lib = f"-L{libdir}"
        lp_env["LIBRARY_PATH"] = os.pathsep.join(
            str(x) for x in (libdir, lp_env.get("LIBRARY_PATH")) if x)
        opts.extend([f"-Dc_link_args={lib}", f"-Dcpp_link_args={lib}"])
    opts.extend([f"-Dc_args={cflags}", f"-Dcpp_args={cflags}"])
    cfg_key = compute_key({
        "receipt_key": env.get("YU_COMPONENT_BUILD_KEY", ""),
        "stage": "libplacebo",
        "source": git_source_fingerprint(src_lp, submodules=submodules),
        "prefix": str(prefix),
        "opts": opts,
        "vulkan_sdk": str(vulkan_sdk) if vulkan_sdk else "",
        "compiler_sdk": str(compiler_sdk) if compiler_sdk else "",
        "cc": tool_fingerprint("gcc"),
        "cxx": tool_fingerprint("g++"),
        "ccache": tool_fingerprint(ccache_bin),
    })
    meson_incremental(
        src_lp, build_dir, prefix, opts, lp_env, jobs,
        cfg_key=cfg_key, ccache_bin=ccache_bin, reconfigure=reconfigure, clearcache=True,
    )


def build_cb1_core(src_cb1, build_dir, prefix, ff, lp, stock_ff_inc, jobs, run_core_tests, env, *,
                   ccache_bin=None, reconfigure=False):
    t0 = time.monotonic()
    cmake_args = [
        "cmake", "-S", src_cb1, "-B", build_dir, "-G", "Ninja",
        "-DCMAKE_BUILD_TYPE=Release", f"-DCMAKE_INSTALL_PREFIX={prefix}", "-DCMAKE_INSTALL_LIBDIR=lib",
        f"-DCMAKE_PREFIX_PATH={ff};{lp}",
        "-DCB1_INSTALL_SDK=ON", "-DCB1_BUILD_TESTS=ON", "-DCB1_PORT_TESTS=ON",
        f"-DCB1_PORT_STOCK_INCLUDE={stock_ff_inc.resolve(strict=True)}",
        "-DCB1_ENABLE_HDR10_AI=OFF",
    ]
    if ccache_bin:
        cmake_args.append(f"-DCMAKE_C_COMPILER_LAUNCHER={ccache_bin}")
    cfg_key = compute_key({
        "receipt_key": env.get("YU_COMPONENT_BUILD_KEY", ""),
        "stage": "cb1",
        "source": git_source_fingerprint(src_cb1),
        "cmake_args": [str(x) for x in cmake_args],
        "ffmpeg_lib": fingerprint_dir(ff / "lib", patterns=("*.so*",)),
        "ffmpeg_dovi_h": sha256_file(ff / "include/libavutil/dovi_meta.h"),
        "placebo_lib": fingerprint_dir(lp / "lib", patterns=("*.so*",)),
        "placebo_hdr": fingerprint_dir(lp / "include/libplacebo", patterns=("*.h",)),
        "stock_ff_dovi_h": sha256_file(stock_ff_inc / "libavutil/dovi_meta.h"),
        "cc": tool_fingerprint("gcc"),
        "ccache": tool_fingerprint(ccache_bin),
    })
    key_file = build_dir / ".yu-configure.key"
    install_key_file = prefix / ".yu-install.key"
    need_cfg = reconfigure or not (build_dir / "CMakeCache.txt").is_file() or read_key(key_file) != cfg_key
    if need_cfg:
        run(*cmake_args, env=env)
        write_key(key_file, cfg_key)
        install_key_file.unlink(missing_ok=True)
    else:
        print(f"[p4-skip] cb1 cmake configure unchanged (key={cfg_key[:12]})")

    out = run_capture("cmake", "--build", build_dir, "--parallel", jobs, env=env)
    no_work = "ninja: no work to do." in out
    if not (no_work and not need_cfg and read_key(install_key_file) == cfg_key and not run_core_tests):
        run("ctest", "--test-dir", build_dir, "--output-on-failure",
            "-R", "cb1_sdk_host_contract|trim_contract|ffmpeg_port_abi|ffmpeg_port_stock_header_rejected", env=env)
        if run_core_tests:
            run("ctest", "--test-dir", build_dir, "--output-on-failure", env=env)
        run("cmake", "--install", build_dir, env=env)
        write_key(install_key_file, cfg_key)
        print(f"[timing] cb1 stage completed in {time.monotonic() - t0:.2f}s")
    else:
        print(f"[p4-skip] cb1 build/install up-to-date ({time.monotonic() - t0:.2f}s)")


def compute_hdr210_spirv_key(hdr_src: Path, dxc: Path, spirv_val: Path, spirv_dis: Path,
                             vk_p3=True, vk_p4=True, spirv_opt="") -> str:
    """Strict SPIR-V cache key covering assets.def, all shaders & .hlsli includes, compiler scripts, tools, and flags."""
    return compute_key({
        "schema": 1,
        "assets_def": sha256_file(hdr_src / "src/gpu/assets.def"),
        "shaders_and_includes": fingerprint_dir(hdr_src / "shaders"),
        "shader_tools": fingerprint_dir(hdr_src / "tools", patterns=("*.py",)),
        "dxc": tool_fingerprint(dxc),
        "spirv_val": tool_fingerprint(spirv_val),
        "spirv_dis": tool_fingerprint(spirv_dis),
        "vk_p3": vk_p3,
        "vk_p4": vk_p4,
        "spirv_opt": spirv_opt,
        "python_mm": f"{sys.version_info.major}.{sys.version_info.minor}",
    })


def build_hdr210(root, hdr_src, build_dir, prefix, lp, vk_headers, dxc, spirv_val, spirv_dis, jobs, env, *,
                 ccache_bin=None, shader_cache=True, reconfigure=False):
    t0 = time.monotonic()
    hdr_src = hdr_src.resolve(strict=True)
    spirv_key = compute_hdr210_spirv_key(hdr_src, dxc, spirv_val, spirv_dis, vk_p3=True, vk_p4=True, spirv_opt="")
    spirv_cache_dir = root / "out/linux-x64/.cache/hdr210-spirv" / spirv_key

    cmake_args = [
        "cmake", "-S", hdr_src, "-B", build_dir, "-G", "Ninja",
        "-DCMAKE_BUILD_TYPE=Release", f"-DCMAKE_INSTALL_PREFIX={prefix}",
        "-DHDR210_ENABLE_D3D11=OFF", "-DHDR210_ENABLE_VULKAN=ON",
        "-DHDR210_VK_P3=ON", "-DHDR210_VK_P4=ON",
        f"-DLIBPLACEBO_SDK={lp.resolve(strict=True)}",
        f"-DHDR210_VULKAN_INCLUDE_DIR={vk_headers.resolve(strict=True)}",
        f"-DHDR210_DXC_EXECUTABLE={dxc.resolve(strict=True)}",
        f"-DHDR210_SPIRV_VAL_EXECUTABLE={spirv_val.resolve(strict=True)}",
        f"-DHDR210_SPIRV_DIS_EXECUTABLE={spirv_dis.resolve(strict=True)}",
    ]
    if ccache_bin:
        cmake_args.append(f"-DCMAKE_C_COMPILER_LAUNCHER={ccache_bin}")

    cfg_key = compute_key({
        "receipt_key": env.get("YU_COMPONENT_BUILD_KEY", ""),
        "stage": "hdr210",
        "source": git_source_fingerprint(hdr_src),
        "cmake_args": [str(x) for x in cmake_args],
        "spirv_key": spirv_key,
        "placebo_lib": fingerprint_dir(lp / "lib", patterns=("*.so*",)),
        "placebo_hdr": fingerprint_dir(lp / "include/libplacebo", patterns=("*.h",)),
        "vk_headers": fingerprint_dir(vk_headers, patterns=("*.h",)),
        "cc": tool_fingerprint("gcc"),
        "ccache": tool_fingerprint(ccache_bin),
    })
    key_file = build_dir / ".yu-configure.key"
    install_key_file = prefix / ".yu-install.key"
    need_cfg = reconfigure or not (build_dir / "CMakeCache.txt").is_file() or read_key(key_file) != cfg_key

    if need_cfg:
        run(*cmake_args, env=env)
        write_key(key_file, cfg_key)
        install_key_file.unlink(missing_ok=True)
    else:
        print(f"[p4-skip] hdr210 cmake configure unchanged (key={cfg_key[:12]})")

    # Restore cached SPIR-V artifacts when exact key hits and generated-spirv is absent/stale.
    gen_spirv = build_dir / "generated-spirv"
    gen_key_file = gen_spirv / ".yu-spirv.key"
    if shader_cache and spirv_cache_dir.is_dir() and read_key(gen_key_file) != spirv_key:
        if (spirv_cache_dir / "spirv_manifest.json").is_file():
            if gen_spirv.exists():
                shutil.rmtree(gen_spirv)
            shutil.copytree(spirv_cache_dir, gen_spirv)
            # Touch restored outputs slightly newer than CMake-generated opt config so Ninja skips DXC.
            now = time.time() + 1.0
            for f in gen_spirv.rglob("*"):
                if f.is_file():
                    os.utime(f, (now, now))
            write_key(gen_key_file, spirv_key)
            print(f"[p4-cache] HDR210 SPIR-V cache HIT (key={spirv_key[:12]})")

    out = run_capture("cmake", "--build", build_dir, "--parallel", jobs, env=env)
    no_work = "ninja: no work to do." in out

    # Populate SPIR-V cache atomically on miss after successful build + validate_spirv CTest.
    if not (no_work and not need_cfg and read_key(install_key_file) == cfg_key):
        run("ctest", "--test-dir", build_dir, "--output-on-failure", env=env)
        if shader_cache and (gen_spirv / "spirv_manifest.json").is_file() and not spirv_cache_dir.is_dir():
            spirv_cache_dir.parent.mkdir(parents=True, exist_ok=True)
            tmp_cache = Path(tempfile.mkdtemp(prefix="spirv-save.", dir=spirv_cache_dir.parent))
            try:
                dst = tmp_cache / "payload"
                shutil.copytree(gen_spirv, dst, ignore=shutil.ignore_patterns(".yu-spirv.key"))
                try:
                    dst.rename(spirv_cache_dir)
                except OSError:
                    pass
            finally:
                shutil.rmtree(tmp_cache, ignore_errors=True)
            write_key(gen_key_file, spirv_key)
            print(f"[p4-cache] HDR210 SPIR-V cached (key={spirv_key[:12]})")
        run("cmake", "--install", build_dir, env=env)
        write_key(install_key_file, cfg_key)
        print(f"[timing] hdr210 stage completed in {time.monotonic() - t0:.2f}s")
    else:
        # Ensure cache is populated even if built prior to P4.
        if shader_cache and (gen_spirv / "spirv_manifest.json").is_file() and not spirv_cache_dir.is_dir():
            spirv_cache_dir.parent.mkdir(parents=True, exist_ok=True)
            tmp_cache = Path(tempfile.mkdtemp(prefix="spirv-save.", dir=spirv_cache_dir.parent))
            try:
                dst = tmp_cache / "payload"
                shutil.copytree(gen_spirv, dst, ignore=shutil.ignore_patterns(".yu-spirv.key"))
                dst.rename(spirv_cache_dir)
            finally:
                shutil.rmtree(tmp_cache, ignore_errors=True)
            print(f"[p4-cache] HDR210 SPIR-V cached from existing build (key={spirv_key[:12]})")
        print(f"[p4-skip] hdr210 build/install up-to-date ({time.monotonic() - t0:.2f}s)")


def build_mpv_variant(src_mpv, build_dir, prefix, ff, lp, core, hdr, rpath_link, embedded, jobs, env, integration, *,
                      ff_bin=None, ccache_bin=None, reconfigure=False, clearcache=False):
    civet = src_mpv / "subprojects/cinema-civetweb"
    native.verify_git(civet, integration["civetweb"])
    if (civet / "meson.build").read_bytes() != (src_mpv / "subprojects/packagefiles/cinema-civetweb/meson.build").read_bytes():
        raise RuntimeError("CivetWeb wrapper mismatch")
    mpv_env = env.copy()
    if ff_bin:
        ff_bin_str = str(ff_bin)
        parts = [p for p in mpv_env.get("PATH", "").split(os.pathsep) if p and p != ff_bin_str]
        mpv_env["PATH"] = os.pathsep.join(parts)
    opts = [
        "-Dcb1-adapter=enabled", "-Dgpl=true", "-Ddefault_library=shared",
        "-Dhdr210=enabled", f"-Dhdr210-sdk={hdr}", "-Dvulkan=enabled", "-Dx11=enabled", "-Dwayland=enabled",
        "-Ddrm=enabled", "-Dvaapi=enabled", "-Dvaapi-drm=enabled", "-Dvaapi-wayland=disabled",
        "-Dgl=enabled", "-Dgl-x11=disabled", "-Dplain-gl=enabled", "-Dvdpau=disabled", "-Duchardet=disabled",
        "-Dlibbluray=enabled", "-Dalsa=enabled", "-Dpulse=enabled", "-Ddvdnav=disabled", "-Ddvda=disabled",
        "-Dlibmpv=true", f"-Dcplayer={str(not embedded).lower()}",
        "-Dlua=disabled" if embedded else "-Dlua=luajit",
        "-Dlcms2=enabled", "-Dlibavdevice=enabled",
        "-Dmanpage-build=disabled", "-Dhtml-build=disabled", "-Dpdf-build=disabled",
        f"-Dtests={str(not embedded).lower()}",
    ]
    if rpath_link:
        opts.append(f"-Dc_link_args=-Wl,-rpath-link,{rpath_link.resolve(strict=True)}")

    cfg_key = compute_key({
        "receipt_key": env.get("YU_COMPONENT_BUILD_KEY", ""),
        "stage": "mpv-embedded" if embedded else "mpv-native",
        "source": git_source_fingerprint(src_mpv, submodules={"subprojects/cinema-civetweb": integration["civetweb"]}),
        "prefix": str(prefix),
        "opts": opts,
        "ffmpeg_lib": fingerprint_dir(ff / "lib", patterns=("*.so*",)),
        "placebo_lib": fingerprint_dir(lp / "lib", patterns=("*.so*",)),
        "cb1_lib": fingerprint_dir(core / "lib", patterns=("*.a", "*.pc")),
        "hdr210_lib": fingerprint_dir(hdr / "lib", patterns=("*.so*",)),
        "cc": tool_fingerprint("gcc"),
        "ccache": tool_fingerprint(ccache_bin),
    })
    meson_incremental(
        src_mpv, build_dir, prefix, opts, mpv_env, jobs,
        cfg_key=cfg_key, ccache_bin=ccache_bin, reconfigure=reconfigure, clearcache=clearcache,
    )


def atomic_swap_dir(src_new: Path, target: Path):
    backup = None
    if target.exists():
        backup = target.with_name(f"{target.name}.prev.{os.getpid()}")
        if backup.exists():
            shutil.rmtree(backup)
        target.rename(backup)
    try:
        src_new.rename(target)
    except BaseException:
        if backup is not None and backup.exists():
            backup.rename(target)
        raise
    if backup and backup.exists():
        shutil.rmtree(backup)


def stage_sdk(root, out_dir, app_dir, patchelf, profile, env, *, task_contract: Path | None = None):
    t0 = time.monotonic()
    sdk_script = (app_dir / "scripts/linux/cb1_sdk.py").resolve(strict=True)
    stage_root = out_dir / "stage"
    stage_root.mkdir(parents=True, exist_ok=True)
    tmp_stage = Path(tempfile.mkdtemp(prefix="stage-new.", dir=out_dir))
    extra = ["--task-contract", str(task_contract)] if task_contract else []
    try:
        run("python3", "-B", sdk_script, "stage", root, tmp_stage, patchelf.resolve(strict=True),
            "--out-dir", out_dir, "--profile", profile, *extra, env=env)
        clean = clean_loader_env(env)
        if task_contract:
            clean["YU_TASK_CONTRACT"] = str(task_contract)
        run("python3", "-B", sdk_script, "verify", tmp_stage / "embedded", "embedded",
            "--profile", profile, *extra, env=clean)
        run("python3", "-B", sdk_script, "verify", tmp_stage / "native", "native",
            "--profile", profile, *extra, env=clean)
    except Exception:
        shutil.rmtree(tmp_stage, ignore_errors=True)
        raise
    for slot in ("embedded", "native"):
        atomic_swap_dir(tmp_stage / slot, stage_root / slot)
    shutil.rmtree(tmp_stage, ignore_errors=True)
    print(f"Staged and verified {profile.upper()} embedded/native SDKs at {stage_root} ({time.monotonic() - t0:.2f}s)")


def stage_standalone(root, out_dir, patchelf, profile, env, *, task_contract: Path | None = None):
    t0 = time.monotonic()
    standalone_script = (HERE / "linux_cb1_standalone.py").resolve(strict=True)
    stage_root = out_dir / "stage"
    stage_root.mkdir(parents=True, exist_ok=True)
    tmp_parent = Path(tempfile.mkdtemp(prefix="standalone-new.", dir=out_dir))
    tmp_dest = tmp_parent / "standalone"
    extra = ["--task-contract", str(task_contract)] if task_contract else []
    try:
        run("python3", "-B", standalone_script, "stage",
            "--root", root, "--out-dir", out_dir, "--dest", tmp_dest,
            "--patchelf", patchelf.resolve(strict=True), "--profile", profile, *extra, env=env)
        clean = clean_loader_env(env)
        if task_contract:
            clean["YU_TASK_CONTRACT"] = str(task_contract)
        run("python3", "-B", standalone_script, "verify", tmp_dest, "--profile", profile, *extra, env=clean)
        run("python3", "-B", standalone_script, "smoke", tmp_dest,
            "--profile", profile, "--scratch", out_dir / "tmp", *extra, env=clean)
    except Exception:
        shutil.rmtree(tmp_parent, ignore_errors=True)
        raise
    atomic_swap_dir(tmp_dest, stage_root / "standalone")
    shutil.rmtree(tmp_parent, ignore_errors=True)
    print(f"Staged and verified {profile.upper()} standalone portable mpv at {stage_root / 'standalone'} ({time.monotonic() - t0:.2f}s)")


def _switch_flutter_build_cache(root: Path, app_dir: Path, profile: str, *, task=None):
    switch_linux_profile(root, app_dir, profile, task=task)
    mimalloc_src = root / "deps/offline-archives/mimalloc-2.1.2.tar.gz"
    if mimalloc_src.is_file():
        mimalloc_dst = app_dir / "build/linux/x64/release/mimalloc-2.1.2.tar.gz"
        if not mimalloc_dst.is_file() or mimalloc_dst.stat().st_size != mimalloc_src.stat().st_size:
            mimalloc_dst.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(mimalloc_src, mimalloc_dst)

def build_app(root, out_dir, src_mpv, app_dir, pub_cache, profile, lock_path, jobs, *,
              stage_dir: Path | None = None, task_ctx: dict | None = None):
    t0 = time.monotonic()
    app_dir = app_dir.resolve(strict=True)
    contract_script = (app_dir / "scripts/linux/cb1_contract.py").resolve(strict=True)
    sdk_script = (app_dir / "scripts/linux/cb1_sdk.py").resolve(strict=True)
    task_contract = task_ctx["task_contract_path"] if task_ctx else None

    if task_ctx:
        # Same application worktree can be used by both QA and FULL.
        _switch_flutter_build_cache(root, app_dir, profile, task=task_ctx["task"])
        if task_contract:
            run("python3", "-B", contract_script, "check", "--profile", profile,
                "--task-contract", task_contract)
        else:
            run("python3", "-B", contract_script, "check", "--profile", profile, "--build-lock", lock_path)
    else:
        run("python3", "-B", contract_script, "check", "--profile", profile, "--build-lock", lock_path)
        _switch_flutter_build_cache(root, app_dir, profile)

    ui_tools = (root / "deps/toolchains/ui").resolve(strict=True)
    ui_sysroot = (ui_tools / "sysroot").resolve(strict=True)
    tmp_dir = out_dir / "tmp"
    app_home = tmp_dir / "flutter-home"
    for d in (tmp_dir, app_home, app_home / ".config", app_home / ".cache", app_home / ".local/share"):
        d.mkdir(parents=True, exist_ok=True)
    eff_stage_dir = (stage_dir or (out_dir / "stage")).resolve(strict=True)
    profile_key = f"cb1-dv-{profile}"

    app_env = os.environ.copy()
    prepend_env_paths(app_env, "PATH", [
        ui_tools / "flutter/bin",
        ui_sysroot / "usr/bin",
        first_existing(root / "deps/toolchains/host-tools/bin"),
        first_existing(Path.home() / ".local/bin"),
    ])
    app_env["HOME"] = str(app_home)
    app_env["XDG_CONFIG_HOME"] = str(app_home / ".config")
    app_env["XDG_CACHE_HOME"] = str(app_home / ".cache")
    app_env["XDG_DATA_HOME"] = str(app_home / ".local/share")
    app_env["CC"] = str(ui_sysroot / "usr/bin/clang-18")
    app_env["CXX"] = str(ui_sysroot / "usr/bin/clang++-18")
    app_env["LD_LIBRARY_PATH"] = os.pathsep.join([
        str(ui_sysroot / "usr/lib/x86_64-linux-gnu"),
        str(ui_sysroot / "usr/lib/llvm-18/lib"),
        "/usr/lib/llvm-18/lib",
    ])
    app_env["PKG_CONFIG_PATH"] = os.pathsep.join([
        str(ui_sysroot / "usr/lib/x86_64-linux-gnu/pkgconfig"),
        str(ui_sysroot / "usr/share/pkgconfig"),
        "/usr/lib/x86_64-linux-gnu/pkgconfig",
        "/usr/share/pkgconfig",
    ])
    app_env["PKG_CONFIG_SYSROOT_DIR"] = str(ui_sysroot)
    app_env["LIBRARY_PATH"] = str(ui_sysroot / "usr/lib/x86_64-linux-gnu")
    app_env["FLY_PERF_MPV_DIR"] = str(eff_stage_dir / "embedded")
    app_env["FLY_HDR210_VULKAN_RUNTIME"] = str(eff_stage_dir / "native")
    app_env["FLY_MPV_PROFILE"] = profile_key
    app_env["FLY_PERF_MPV_SOURCE_DIR"] = str(src_mpv.resolve(strict=True))
    app_env["CMAKE_BUILD_PARALLEL_LEVEL"] = str(jobs)
    app_env["TMPDIR"] = str(tmp_dir)
    if task_contract:
        app_env["YU_TASK_CONTRACT"] = str(task_contract)
    else:
        app_env.pop("YU_TASK_CONTRACT", None)
    if pub_cache:
        pub_cache_resolved = pub_cache.resolve(strict=True)
        app_env["PUB_CACHE"] = str(pub_cache_resolved)
        ft_dir = ui_tools / "flutter/packages/flutter_tools"
        ft_cfg = ft_dir / ".dart_tool/package_config.json"
        if ft_dir.is_dir() and (not ft_cfg.is_file() or str(pub_cache_resolved) not in ft_cfg.read_text(errors="ignore")):
            dart_bin = ui_tools / "flutter/bin/cache/dart-sdk/bin/dart"
            ft_env = app_env.copy()
            ft_env["FLUTTER_ROOT"] = str(ui_tools / "flutter")
            run(dart_bin, "pub", "--suppress-analytics", "--directory", ft_dir, "get", "--offline", env=ft_env)
    app_env["FLUTTER_SUPPRESS_ANALYTICS"] = "true"
    app_env["DART_SUPPRESS_ANALYTICS"] = "true"
    app_env["CI"] = "true"

    run("flutter", "pub", "get", "--offline", cwd=app_dir, env=app_env)
    run("flutter", "build", "linux", "--release", "--no-pub",
        f"--dart-define=YU_LINUX_DV_PROFILE={profile_key}", cwd=app_dir, env=app_env)

    bundle = (app_dir / "build/linux/x64/release/bundle").resolve(strict=True)
    clean = clean_loader_env(app_env)
    extra = ["--task-contract", str(task_contract)] if task_contract else []
    if task_contract:
        clean["YU_TASK_CONTRACT"] = str(task_contract)
    run("python3", "-B", sdk_script, "verify", bundle, "installed", "--profile", profile, *extra, env=clean)
    run("python3", "-B", sdk_script, "verify", bundle / "data/hdr210-vulkan", "native",
        "--profile", profile, *extra, env=clean)

    tmp_app = Path(tempfile.mkdtemp(prefix="app-new.", dir=out_dir))
    app_copy = tmp_app / "app"
    shutil.copytree(bundle, app_copy, symlinks=True)
    if task_ctx:
        marker_payload = {
            "schema": 1,
            "dev_task": task_ctx["task"],
            "publishable": False,
            "profile": profile,
            "engine_changed": task_ctx["engine_changed"],
            "overrides": task_ctx["workspace"].get("overrides", {}),
            "private_overrides": task_ctx["workspace"].get("private_overrides", {}),
        }
        (app_copy / ".yu-dev-task.json").write_text(
            json.dumps(marker_payload, indent=2, sort_keys=True) + "\n", encoding="utf-8"
        )
    try:
        run("python3", "-B", sdk_script, "verify", app_copy, "installed", "--profile", profile, *extra, env=clean)
        run("python3", "-B", sdk_script, "verify", app_copy / "data/hdr210-vulkan", "native",
            "--profile", profile, *extra, env=clean)
    except Exception:
        shutil.rmtree(tmp_app, ignore_errors=True)
        raise
    atomic_swap_dir(app_copy, out_dir / "app")
    shutil.rmtree(tmp_app, ignore_errors=True)
    tag = f"TASK:{task_ctx['task']}" if task_ctx else profile.upper()
    print(f"Built and verified YU Player ({tag}) at {out_dir / 'app/fly_narwhal'} ({time.monotonic() - t0:.2f}s)")


def publish_artifacts(root, out_dir, app_dir, profile, lock_path, lock, targets, *,
                      paths, prefixes, common):
    if profile != "full" or out_dir.resolve() != (root / "out/linux-x64/full").resolve():
        raise RuntimeError("Formal publish requires the canonical full baseline")
    if HERE.parent != (root / "src/mpv-winbuild").resolve() or app_dir.resolve() != (root/"src/yuplayer").resolve():
        raise RuntimeError("Formal publish forbids source overrides")
    actual = receipts.all_sources(paths, lock["libplacebo_submodules"])
    provenance.require_clean_sources(actual)
    verify_private_pin(app_dir, paths["hdr210-gpu"])
    for component in receipts.COMPONENTS:
        receipts.verify_component(out_dir, component, profile=profile, common=common,
            paths=paths, prefixes=prefixes, lp_submodules=lock["libplacebo_submodules"])
    verify_stage_receipts(out_dir, paths, prefixes, profile, common, lock)
    contract_script = (app_dir / "scripts/linux/cb1_contract.py").resolve(strict=True)
    run("python3", "-B", contract_script, "check", "--profile", profile, "--build-lock", lock_path)
    for target in targets:
        artifact = out_dir / ("app" if target == "app" else "stage/standalone")
        inputs = receipts.stage_inputs(common, prefixes, task=None, app=target=="app",
                                      stage_root=out_dir/"stage", app_dir=app_dir, root=root)
        provenance.verify_receipt(out_dir / "receipts" / (target+".json"), profile=profile,
            stage=target, sources=actual, inputs=inputs, artifact_root=artifact, require_clean=True)

    dist_dir = out_dir / "dist"
    dist_dir.mkdir(parents=True, exist_ok=True)
    clean = clean_loader_env()
    published = []
    if "app" in targets:
        portable_script = (app_dir / "scripts/release/manual_portable.py").resolve(strict=True)
        out = subprocess.check_output([
            "python3", "-B", str(portable_script), "create", "--platform", "linux-x64",
            "--profile", "linux-dv-full", "--bundle", str(out_dir/"app"),
            "--sdk", str(out_dir/"stage/embedded"), "--output", str(dist_dir),
            "--build-receipt", str(out_dir/"receipts/app.json"), "--workspace-root", str(root),
            "--hdr210-src", str(paths["hdr210-gpu"])], env=clean, text=True).strip()
        archive_path = Path(out.splitlines()[-1])
        with tempfile.TemporaryDirectory(prefix=".yu-unpack-", dir=dist_dir) as td:
            run("python3", "-B", portable_script, "extract", archive_path, td, env=clean)
        published.append(archive_path)
    if "standalone" in targets:
        out = subprocess.check_output([
            "python3", "-B", str(HERE/"linux_cb1_standalone.py"), "pack",
            str(out_dir/"stage/standalone"), "--dist-dir", str(dist_dir), "--profile", "full",
            "--build-receipt", str(out_dir/"receipts/standalone.json"),
            "--workspace-root", str(root), "--hdr210-src", str(paths["hdr210-gpu"])],
            env=clean, text=True).strip()
        published.append(Path(out.splitlines()[-1].split(": ", 1)[-1]))
    print("PUBLISH GATE PASS:")
    for item in published:
        print(f"  - {item}")
        print(f"  - {item}.sha256")

def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--root", type=Path, required=True, help="approved workspace root containing src/* and deps/*")
    p.add_argument("--out-dir", type=Path, help="output root (default: <root>/out/linux-x64/<profile>)")
    p.add_argument(
        "--stage",
        choices=("deps", "libplacebo", "core", "hdr210", "mpv", "embedded", "preflight",
                 "stage", "standalone", "app", "publish", "all"),
        required=True,
        help="build stage or 'all' for full sequential Linux pipeline",
    )
    p.add_argument("--jobs", type=int, default=0,
                   help="global compilation concurrency budget (0 = auto from host CPU & RAM)")
    p.add_argument("--profile", choices=("qa", "full"), default="qa")
    p.add_argument("--ccache", choices=("auto", "on", "off"), default="auto",
                   help="C/C++ ccache mode (content-checked, default: auto)")
    p.add_argument("--no-shader-cache", action="store_true",
                   help="disable HDR210 SPIR-V content-addressed cache")
    p.add_argument("--reconfigure", action="store_true",
                   help="force reconfigure of FFmpeg/Meson/CMake even when configure keys match")
    p.add_argument("--vulkan-sdk", type=Path)
    p.add_argument("--compiler-sdk", type=Path, help="optional SDK with usr/include and usr/lib/x86_64-linux-gnu")
    p.add_argument("--hdr210-src", type=Path, help="caller-supplied external authorized HDR210 CMake source tree")
    p.add_argument("--hdr210-sdk", type=Path, help="authorized separate SDK rebuilt against this CB1 libplacebo")
    p.add_argument("--dxc", type=Path, help="SPIR-V-enabled dxc executable for external HDR210 build")
    p.add_argument("--spirv-val", type=Path, help="spirv-val executable for external HDR210 build")
    p.add_argument("--spirv-dis", type=Path, help="spirv-dis executable for external HDR210 build")
    p.add_argument("--stock-ffmpeg-include", type=Path, help="same-version stock FFmpeg headers for CB1 ABI rejection test")
    p.add_argument("--rpath-link", type=Path)
    p.add_argument("--app-dir", type=Path, help="application repo path for stage/app/publish (default: <root>/src/yuplayer)")
    p.add_argument("--patchelf", type=Path, help="patchelf binary path for SDK/standalone staging")
    p.add_argument("--pub-cache", type=Path, help="offline Dart/Flutter pub-cache directory")
    p.add_argument("--skip-app", action="store_true", help="when --stage all, stop after SDK/standalone staging")
    p.add_argument("--publish", action="store_true", help="when --stage all --profile full, also run publish gate")
    p.add_argument("--publish-targets", default="app,standalone",
                   help="comma-separated publish targets: app,standalone (default: both)")
    p.add_argument("--task", help="isolated dev task name under worktrees/<task>/workspace.json (non-publishable)")
    p.add_argument("--ui-only", action="store_true",
                   help="shortcut: only build/verify Flutter UI app against existing/baseline SDKs")
    p.add_argument("--no-wait", action="store_true",
                   help="fail fast if another build holds out/linux-x64/.build.lock instead of queuing")
    p.add_argument("--run-core-tests", action="store_true", help="run complete CB1 test suite")
    a = p.parse_args()
    if a.jobs < 0:
        p.error("jobs must be >= 0 (0 = auto)")
    if a.task and (a.publish or a.stage == "publish"):
        p.error("Formal --publish is strictly forbidden for --task dev builds; merge into clean baseline first")
    if (a.out_dir or a.app_dir or a.hdr210_sdk):
        p.error("Source/output/SDK overriding is not supported by the receipt-gated pipeline; use an isolated --task")
    if (a.publish or a.stage == "publish") and (a.profile != "full" or a.skip_app):
        p.error("Formal publication requires the canonical full baseline")

    t_total = time.monotonic()
    jobs, cpus, mem_gib = resolve_global_jobs(a.jobs if a.jobs > 0 else None)

    root = a.root.resolve(strict=True)
    if not a.task and HERE.parent != canonical_path(root, root/"src/mpv-winbuild"):
        p.error("Non-baseline builder requires --task")
    canonical_path(root, root/"out/linux-x64/.build.lock")
    canonical_path(root, root/"out/linux-x64/.private-source.json")
    canonical_path(root, root/"out/linux-x64/.cache")
    if not a.task:
        validate_output_paths(root, root/"out/linux-x64"/a.profile)
    lock_path, lock, ff_options = load_profile_lock(a.profile)
    integration = lock["integration"]

    lock_label = f"{a.profile}:task:{a.task}" if a.task else f"{a.profile}:baseline"
    with acquire_build_lock(root, lock_label, no_wait=a.no_wait):
        task_ctx = None
        ws = load_workspace_manifest(root, a.task)[1] if a.task else None
        resolved_hdr = resolve_private_source(root, a.hdr210_src, ws)
        if a.task and ws and "hdr210" in ws.get("private_overrides", {}):
            if not resolved_hdr:
                p.error("Private task override requires authorized base --hdr210-src")
        elif not resolved_hdr:
            p.error("Pass --hdr210-src <authorized HDR210 checkout> (or use a previously registered local path)")
        if a.hdr210_src:
            # Persist only in local task state, or baseline output registry.
            # Neither is copied into a publishable artifact.
            if ws is not None:
                ws_path = root / "worktrees" / a.task / "workspace.json"
                ws["private_base_source"] = str(resolved_hdr)
                ws["private_base_revisions"] = ws.get("private_base_revisions", {"hdr210": native.out("git", "-C", resolved_hdr, "rev-parse", "HEAD")})
                ws_path.write_text(json.dumps(ws, indent=2, sort_keys=True)+"\n")
            else:
                (root/"out/linux-x64/.private-source.json").write_text(json.dumps({"path":str(resolved_hdr)})+"\n")
        options = default_build_options()
        options.update(ccache=a.ccache, shader_cache=not a.no_shader_cache)
        for flag in ("vulkan_sdk", "compiler_sdk", "dxc", "spirv_val", "spirv_dis",
                     "stock_ffmpeg_include", "rpath_link", "patchelf", "pub_cache"):
            value = getattr(a, flag)
            if value:
                options["external_inputs"][flag] = receipts.path_identity(value)
        # Custom tool/dependency paths are recorded but cannot mint a formal
        # release; standard baseline builds can reproduce exactly these gates.
        common = receipts.workspace_inputs(root, profile=a.profile, lock_path=lock_path, options=options)
        if a.task:
            task_ctx = resolve_task_context(
                root, a.profile, a.task, lock,
                hdr210_src=resolved_hdr, materialize=True, reconfigure=a.reconfigure,
                common_inputs=common,
            )
            src = task_ctx["src"]
            out_dir = a.out_dir.resolve() if a.out_dir else task_ctx["task_out"]
            eff_hdr_src = task_ctx["hdr210_src"]
            ff = task_ctx["prefixes"]["ffmpeg"]
            lp = task_ctx["prefixes"]["libplacebo"]
            core = task_ctx["prefixes"]["cb1"]
            hdr = a.hdr210_sdk.resolve() if a.hdr210_sdk else task_ctx["prefixes"]["hdr210"]
            mpv_native = task_ctx["prefixes"]["mpv-native"]
            mpv_embedded = task_ctx["prefixes"]["mpv-embedded"]
            stage_root = task_ctx["stage_root"]
        else:
            src = check_source(root, lock)
            out_dir = a.out_dir.resolve() if a.out_dir else (root / "out/linux-x64" / a.profile)
            eff_hdr_src = resolved_hdr
            prefix = out_dir / "prefix"
            ff = prefix / "ffmpeg"
            lp = prefix / "libplacebo"
            core = prefix / "cb1"
            hdr = a.hdr210_sdk.resolve() if a.hdr210_sdk else (prefix / "hdr210")
            mpv_native = prefix / "mpv-native"
            mpv_embedded = prefix / "mpv-embedded"
            stage_root = out_dir / "stage"

        if task_ctx:
            explicit_components = {"libplacebo":"libplacebo", "core":"cb1",
                                   "hdr210":"hdr210", "mpv":"mpv-native", "embedded":"mpv-embedded"}
            if a.stage in explicit_components and not task_ctx["rebuild"][explicit_components[a.stage]]:
                p.error("Explicit stage would write a reused baseline prefix; use --stage all or --reconfigure")
            if a.stage in ("stage", "standalone") and task_ctx["reuse_baseline_stage"]:
                p.error("Task reuses a qualified baseline stage; use --stage all to avoid overwriting it")
        build = out_dir / "build"
        prefix = out_dir / "prefix"
        for path in (out_dir, build, prefix, out_dir / "tmp"):
            path.mkdir(parents=True, exist_ok=True)

        tc = root / "deps/toolchains"
        vulkan_sdk = a.vulkan_sdk or first_existing(tc / "vulkan/sdkroot")
        compiler_sdk = a.compiler_sdk or first_existing(tc / "vulkan/sdk")
        stock_ff_inc = a.stock_ffmpeg_include or first_existing(
            root / "deps/stock-abi-headers/ffmpeg/include",
            root / "deps/ffmpeg/include",
        )
        rpath_link = a.rpath_link or first_existing(tc / "mpv/sysroot/usr/lib/x86_64-linux-gnu")
        dxc = a.dxc or first_existing(tc / "vulkan/dxc/bin/dxc")
        spirv_val = a.spirv_val or first_existing(tc / "vulkan/sdk/usr/bin/spirv-val")
        spirv_dis = a.spirv_dis or first_existing(tc / "vulkan/sdk/usr/bin/spirv-dis")
        patchelf = a.patchelf or first_existing(
            tc / "host-tools/bin/patchelf",
            shutil.which("patchelf"),
        )
        pub_cache = a.pub_cache or first_existing(root / "deps/pub-cache")

        if task_ctx:
            app_dir = task_ctx["app_src"]
            if not task_ctx["overridden"]["yuplayer"]:
                ensure_detached_worktree(root/"src/yuplayer", app_dir,
                    task_ctx["workspace"]["base_revisions"]["yuplayer"],
                    kind="yuplayer", root=root, lock=lock)
        else:
            app_dir = root/"src/yuplayer"
        base_sdk_scripts_dir = app_dir
        paths = publish_source_paths(root, src, eff_hdr_src, app_dir)
        prefixes = {"ffmpeg":ff, "libplacebo":lp, "cb1":core, "hdr210":hdr,
                    "mpv-native":mpv_native, "mpv-embedded":mpv_embedded}
        if not task_ctx:
            provenance.require_clean_sources(receipts.all_sources(paths, lock["libplacebo_submodules"]))
            verify_private_pin(app_dir, eff_hdr_src)
        if (a.publish or a.stage=="publish") and options["external_inputs"]:
            p.error("Formal publish requires the fixed baseline toolchain")

        vk_headers = src["libplacebo"] / "3rdparty/Vulkan-Headers/include"
        env = configure_engine_env(root, out_dir, ff, lp, core, hdr if hdr.exists() else None, rpath_link)
        ccache_bin, ccache_status = configure_ccache(root, a.ccache, env)
        shader_cache = not a.no_shader_cache
        target_tag = f"task:{a.task}" if a.task else "baseline"
        print(f"[budget] target={target_tag} profile={a.profile} host={cpus}CPU/{mem_gib:.1f}GiB "
              f"global_jobs={jobs} ccache={ccache_status} spirv_cache={'on' if shader_cache else 'off'}")

        publish_targets = [t.strip() for t in a.publish_targets.split(",") if t.strip()]
        if not set(publish_targets) <= {"app", "standalone"} or not publish_targets:
            p.error("--publish-targets must be a subset of app,standalone")

        if a.ui_only:
            if task_ctx and any(task_ctx["rebuild"].values()):
                p.error(
                    f"--ui-only cannot be used on task '{a.task}' because engine repos are modified; "
                    "run full task build instead"
                )
            stages = ["stage", "app"] if task_ctx and not task_ctx["reuse_baseline_stage"] else ["app"]
        elif a.stage == "all":
            if task_ctx:
                rb = task_ctx["rebuild"]
                stages = []
                if rb["ffmpeg"] or rb["libplacebo"]:
                    stages.append("deps")
                if rb["cb1"]:
                    stages.append("core")
                if rb["hdr210"]:
                    stages.append("hdr210")
                if rb["mpv-native"]:
                    stages.append("mpv")
                if rb["mpv-embedded"]:
                    stages.append("embedded")
                if task_ctx["engine_changed"]:
                    stages.extend(["preflight", "stage"])
                    if a.profile == "full":
                        stages.append("standalone")
                elif not task_ctx["reuse_baseline_stage"]:
                    stages.append("stage")
                if not a.skip_app:
                    stages.append("app")
            else:
                stages = ["deps", "core", *(["hdr210"] if eff_hdr_src else []), "mpv", "embedded", "preflight", "stage"]
                if a.profile == "full":
                    stages.append("standalone")
                if not a.skip_app:
                    stages.append("app")
                if a.publish:
                    stages.append("publish")
        else:
            stages = [a.stage]

        task_contract_path = None
        if task_ctx and task_ctx["engine_changed"]:
            task_contract_path = write_task_contract(task_ctx, lock)
            task_ctx["task_contract_path"] = task_contract_path
        if task_ctx and "app" in stages:
            # Dart is a generated input; freeze it before the stage/standalone/
            # app receipts rather than modifying source identity mid-build.
            command = ["python3", "-B", app_dir/"scripts/linux/cb1_contract.py",
                       "generate", "--profile", a.profile]
            if task_contract_path:
                command += ["--task-contract", task_contract_path]
            run(*command, "--output", app_dir/"lib/services/player/linux_cb1_contract.g.dart")

        def component_owner(comp):
            if task_ctx and not task_ctx["rebuild"][comp]:
                return task_ctx["baseline_out"]
            return out_dir

        def check_components(comps):
            for comp in comps:
                receipts.verify_component(component_owner(comp), comp, profile=a.profile,
                    common=common, paths=paths, prefixes=prefixes,
                    lp_submodules=lock["libplacebo_submodules"])

        def compile_component(comp, callback):
            check_components(receipts.DEPS[comp])
            def run_build(key, fresh):
                build_env = dict(env, YU_COMPONENT_BUILD_KEY=key)
                callback(build_env, fresh)
            receipts.build_component(out_dir, comp, profile=a.profile, common=common,
                paths=paths, prefixes=prefixes, lp_submodules=lock["libplacebo_submodules"],
                build_dir=build/comp, run_build=run_build,
                force=a.reconfigure or (comp=="cb1" and a.run_core_tests))

        def artifact_receipt(stage_name, artifact, action, *, app=False):
            receipt_path = out_dir/"receipts"/(stage_name+".json")
            receipt_path.unlink(missing_ok=True)
            selected_sources = receipts.all_sources(paths, lock["libplacebo_submodules"])
            if not task_ctx:
                provenance.require_clean_sources(selected_sources)
            inputs = receipts.stage_inputs(common, prefixes, task=a.task, app=app,
                          stage_root=stage_root, app_dir=app_dir, root=root)
            action()
            after = receipts.all_sources(paths, lock["libplacebo_submodules"])
            if after != selected_sources:
                raise RuntimeError(f"{stage_name} source changed during build; no receipt issued")
            after_inputs = receipts.stage_inputs(common, prefixes, task=a.task, app=app,
                          stage_root=stage_root, app_dir=app_dir, root=root)
            if inputs != after_inputs:
                raise RuntimeError(f"{stage_name} dependencies/toolchain changed during build")
            provenance.write_receipt(receipt_path, profile=a.profile, stage=stage_name,
                                     sources=after, inputs=inputs, artifact_root=artifact)

        for st in stages:
            if st == "deps":
                if not task_ctx or task_ctx["rebuild"]["ffmpeg"]:
                    compile_component("ffmpeg", lambda e, fresh: build_ffmpeg(
                        src["ffmpeg"], build/"ffmpeg", ff, vk_headers, ff_options, jobs, e,
                        sysroot=first_existing(tc/"mpv/sysroot"), ccache_bin=ccache_bin,
                        reconfigure=fresh))
                else:
                    check_components(("ffmpeg",))
                    print("[reuse] qualified ffmpeg prefix")
                if not task_ctx or task_ctx["rebuild"]["libplacebo"]:
                    compile_component("libplacebo", lambda e, fresh: build_libplacebo(
                        src["libplacebo"], build/"libplacebo", lp, vk_headers, vulkan_sdk,
                        compiler_sdk, lock["libplacebo_submodules"], jobs, e, ccache_bin=ccache_bin,
                        reconfigure=fresh))
                else:
                    check_components(("libplacebo",))
                    print("[reuse] qualified libplacebo prefix")
            elif st == "libplacebo":
                compile_component("libplacebo", lambda e, fresh: build_libplacebo(
                    src["libplacebo"], build/"libplacebo", lp, vk_headers, vulkan_sdk,
                    compiler_sdk, lock["libplacebo_submodules"], jobs, e,
                    ccache_bin=ccache_bin, reconfigure=fresh))
            elif st == "core":
                if not stock_ff_inc:
                    p.error("--stock-ffmpeg-include required")
                compile_component("cb1", lambda e, fresh: build_cb1_core(
                    src["cb1"], build/"cb1", core, ff, lp, stock_ff_inc, jobs,
                    a.run_core_tests, e, ccache_bin=ccache_bin, reconfigure=fresh))
            elif st == "hdr210":
                if not eff_hdr_src or not (dxc and spirv_val and spirv_dis):
                    p.error("HDR210 source, DXC and SPIR-V tools required")
                compile_component("hdr210", lambda e, fresh: build_hdr210(
                    root, eff_hdr_src, build/"hdr210", hdr, lp, vk_headers,
                    dxc, spirv_val, spirv_dis, jobs, e, ccache_bin=ccache_bin,
                    shader_cache=shader_cache, reconfigure=fresh))
                prepend_env_paths(env, "LD_LIBRARY_PATH", [hdr/"lib"])
            elif st in ("mpv", "embedded", "preflight"):
                check_components(("ffmpeg", "libplacebo", "cb1", "hdr210"))
                prepend_env_paths(env, "LD_LIBRARY_PATH", [hdr / "lib"])
                check = ["python3", "-B", HERE/"check-cb1-linux.py", "--ffmpeg-lib", ff/"lib",
                         "--placebo-lib", lp/"lib", "--hdr210-lib", hdr/"lib", "--ffmpeg", ff/"bin/ffmpeg"]
                run(*check, "--deps-only", env=env)
                if st in ("mpv", "embedded"):
                    emb = st == "embedded"
                    comp = "mpv-embedded" if emb else "mpv-native"
                    compile_component(comp, lambda e, fresh: build_mpv_variant(
                        src["mpv"], build/comp, prefixes[comp], ff, lp, core, hdr, rpath_link,
                        emb, jobs, e, integration, ff_bin=ff/"bin", ccache_bin=ccache_bin,
                        reconfigure=fresh))
                if st in ("mpv", "preflight"):
                    run(*check, "--allow-installed-copy", "--mpv", mpv_native/"bin/mpv", "--libmpv", mpv_native/"lib/libmpv.so.2", env=env)
                if st == "preflight":
                    check_components(("mpv-native","mpv-embedded"))
                    run(*check, "--allow-installed-copy", "--mpv", mpv_native/"bin/mpv", "--libmpv", mpv_embedded/"lib/libmpv.so.2", env=env)
            elif st == "stage":
                if not patchelf:
                    p.error("--patchelf required")
                check_components(receipts.COMPONENTS)
                prepend_env_paths(env, "LD_LIBRARY_PATH", [hdr/"lib"])
                # SDK stage produces two independently verified closures.
                for mode in ("embedded","native"):
                    (out_dir/"receipts"/(mode+".json")).unlink(missing_ok=True)
                before = receipts.sdk_sources(paths, lock["libplacebo_submodules"])
                sdk_inputs = receipts.sdk_inputs(common, prefixes, task=a.task, app_dir=app_dir)
                stage_sdk(root, out_dir, base_sdk_scripts_dir, patchelf, a.profile, env,
                          task_contract=task_contract_path)
                if receipts.sdk_sources(paths, lock["libplacebo_submodules"])!=before or (
                    sdk_inputs != receipts.sdk_inputs(common,prefixes,task=a.task,app_dir=app_dir)):
                    raise RuntimeError("Source/dependency modified during SDK staging")
                for mode in ("embedded","native"):
                    provenance.write_receipt(out_dir/"receipts"/(mode+".json"),
                        profile=a.profile, stage=mode, sources=before,
                        inputs=sdk_inputs, artifact_root=out_dir/"stage"/mode)
            elif st == "standalone":
                if not patchelf:
                    p.error("--patchelf required")
                check_components(receipts.COMPONENTS)
                prepend_env_paths(env, "LD_LIBRARY_PATH", [hdr/"lib"])
                artifact_receipt("standalone", out_dir/"stage/standalone", lambda:
                    stage_standalone(root, out_dir, patchelf, a.profile, env,
                                     task_contract=task_contract_path))
            elif st == "app":
                check_components(receipts.COMPONENTS)
                if task_ctx and task_ctx["reuse_baseline_stage"]:
                    verify_stage_receipts(task_ctx["baseline_out"], paths, prefixes, a.profile, common, lock)
                else:
                    # Task-scoped contract already generated on earlier invocation?
                    # A failed/modified stage is never allowed to supply a bundle.
                    verify_stage_receipts(out_dir, paths, prefixes, a.profile, common, lock, task=a.task)
                artifact_receipt("app", out_dir/"app", lambda: build_app(
                    root, out_dir, src["mpv"], app_dir, pub_cache, a.profile, lock_path, jobs,
                    stage_dir=stage_root, task_ctx=task_ctx), app=True)
            elif st == "publish":
                publish_artifacts(root, out_dir, app_dir, a.profile, lock_path, lock,
                                  publish_targets, paths=paths, prefixes=prefixes, common=common)

        if receipts.workspace_inputs(root, profile=a.profile, lock_path=lock_path, options=options) != common:
            raise RuntimeError("Host toolchain/dependency/flags changed during build; receipts require revalidation")

    print(f"[timing] total elapsed: {time.monotonic() - t_total:.2f}s")


if __name__ == "__main__":
    main()
