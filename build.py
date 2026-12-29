#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Unified Linux CLI facade for baseline & multi-repo worktree dev tasks (P4.5).

Commands:
  build.py task create <name> --repos <csv> [--branch feat/<name>] [--profile full|qa]
  build.py task list
  build.py task clean <name> [--delete-branch]
  build.py plan [--task <name>] [--profile full|qa] [--json]
  build.py build [--task <name>] [--profile full|qa] [--ui-only] [--skip-app] [--jobs 0]
  build.py verify [--task <name>] [--profile full|qa]
  build.py publish [--profile full] [--targets app,standalone]
"""
import argparse
from datetime import datetime, timezone
import importlib.util
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys

sys.dont_write_bytecode = True

if sys.platform == "win32":
    from windows_workspace import main as windows_main
    if __name__ == "__main__":
        windows_main()
    raise SystemExit(0)

if not sys.platform.startswith("linux"):
    raise SystemExit("This unified entry point currently supports Linux only. "
                     "Windows: use hdr210/build.ps1 or the existing V9 workspace entry point (P3 pending).")

HERE = Path(__file__).resolve().parent
HDR210_DIR = HERE / "hdr210"
_spec = importlib.util.spec_from_file_location("cb1_linux_builder", HDR210_DIR / "build-cb1-linux.py")
builder = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(builder)

PUBLIC_REPOS = ("ffmpeg", "libplacebo", "cb1", "mpv", "mpv-winbuild", "yuplayer")
ALLOWED_TASK_REPOS = (*PUBLIC_REPOS, "hdr210")
PROTECTED_BRANCHES = {"br_dev_dv", "main", "master", "HEAD"}


def default_root() -> Path:
    # Default workspace root is two levels above <root>/src/mpv-winbuild/build.py -> <root>
    for cand in HERE.parents:
        if (cand / "src/mpv-winbuild").is_dir():
            return cand.resolve()
    return Path.cwd().resolve()


def repo_base_path(root: Path, repo: str, lock: dict, hdr210_src: Path | None = None) -> Path:
    if repo in lock["source"]:
        return (root / lock["source"][repo]["path"]).resolve(strict=True)
    if repo == "mpv-winbuild":
        return (root / "src/mpv-winbuild").resolve(strict=True)
    if repo == "yuplayer":
        return (root / "src/yuplayer").resolve(strict=True)
    if repo == "hdr210":
        if not hdr210_src:
            raise RuntimeError("Overriding 'hdr210' requires explicit --hdr210-src <path>")
        return hdr210_src.resolve(strict=True)
    raise ValueError(f"Unknown repository: {repo}")


def git_out(repo: Path, *args) -> str:
    return subprocess.check_output(["git", "-C", str(repo), *args], text=True).strip()


def git_branch_exists(repo: Path, branch: str) -> bool:
    rc = subprocess.run(
        ["git", "-C", str(repo), "show-ref", "--verify", "--quiet", f"refs/heads/{branch}"]
    ).returncode
    return rc == 0


def git_is_dirty(repo: Path) -> bool:
    out = subprocess.check_output(["git", "-C", str(repo), "status", "--porcelain"], text=True).strip()
    return bool(out)


def cmd_task_create(a):
    root = a.root.resolve(strict=True)
    checked_path(root, root/"out/linux-x64/.build.lock", exists=False)
    with builder.acquire_build_lock(root, "task-create", no_wait=True):
        return _cmd_task_create(a)


def _cmd_task_create(a):
    root = a.root.resolve(strict=True)
    task = builder.validate_task_name(a.name)
    _, lock, _ = builder.load_profile_lock(a.profile)

    repos = [r.strip() for r in a.repos.split(",") if r.strip()]
    if not repos:
        raise SystemExit("--repos must list at least one repository")
    unknown = [r for r in repos if r not in ALLOWED_TASK_REPOS]
    if unknown:
        raise SystemExit(f"Unsupported repo(s) in --repos: {unknown}; allowed: {list(ALLOWED_TASK_REPOS)}")
    # Preserve order, deduplicate
    repos = list(dict.fromkeys(repos))

    branch = a.branch or f"feat/{task}"
    if branch in PROTECTED_BRANCHES:
        raise SystemExit(f"Refusing to create worktree on protected branch: {branch}")
    if subprocess.run(["git", "check-ref-format", "--branch", branch],
                      stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL).returncode != 0:
        raise SystemExit(f"Invalid git branch name: {branch}")

    ws_dir = checked_path(root, root / "worktrees" / task, exists=False)
    ws_file = ws_dir / "workspace.json"
    if ws_dir.exists():
        raise SystemExit(f"Task directory already exists: {ws_dir}")

    hdr210_src = a.hdr210_src.resolve(strict=True) if a.hdr210_src else None
    if "hdr210" in repos and not hdr210_src:
        raise SystemExit("--hdr210-src <path> is required when 'hdr210' is included in --repos")

    base_revisions = {}
    for repo in PUBLIC_REPOS:
        base_repo = repo_base_path(root, repo, lock)
        base_revisions[repo] = git_out(base_repo, "rev-parse", "HEAD")

    private_base_revisions = {}
    if hdr210_src:
        private_base_revisions["hdr210"] = git_out(hdr210_src, "rev-parse", "HEAD")

    ws_dir.mkdir(parents=True, exist_ok=False)
    created = []
    overrides = {}
    private_overrides = {}
    try:
        for repo in repos:
            base_repo = repo_base_path(root, repo, lock, hdr210_src)
            dst = ws_dir / repo
            if git_branch_exists(base_repo, branch):
                builder.run("git", "-C", base_repo, "worktree", "add", dst, branch)
            else:
                builder.run("git", "-C", base_repo, "worktree", "add", "-b", branch, dst, "HEAD")
            created.append((base_repo, dst))
            builder.hydrate_repo_worktree(repo, base_repo, dst, root, lock)
            rel = dst.relative_to(root).as_posix()
            if repo == "hdr210":
                private_overrides["hdr210"] = rel
            else:
                overrides[repo] = rel

        manifest = {
            "schema": 1,
            "task": task,
            "profile": a.profile,
            "branch": branch,
            "created_at": datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
            "base_revisions": base_revisions,
            "overrides": overrides,
            "private_overrides": private_overrides,
        }
        if private_base_revisions:
            manifest["private_base_revisions"] = private_base_revisions
            manifest["private_base_source"] = str(hdr210_src)
        ws_file.write_text(json.dumps(manifest, indent=2, sort_keys=True) + "\n", encoding="utf-8")
    except Exception:
        for base_repo, dst in reversed(created):
            subprocess.run(["git", "-C", str(base_repo), "worktree", "remove", "--force", str(dst)],
                           stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        shutil.rmtree(ws_dir, ignore_errors=True)
        raise

    print(f"Created dev task '{task}' (profile={a.profile}, branch={branch})")
    print(f"  manifest: {ws_file}")
    for repo in repos:
        print(f"  worktree: {ws_dir / repo}")
    print("Next steps:")
    print(f"  python3 {HERE / 'build.py'} plan --task {task} --profile {a.profile}")
    ui_hint = " --ui-only" if repos == ["yuplayer"] else ""
    print(f"  python3 {HERE / 'build.py'} build --task {task} --profile {a.profile}{ui_hint}")


def cmd_task_list(a):
    root = a.root.resolve(strict=True)
    wt_root = root / "worktrees"
    if not wt_root.is_dir():
        print("No dev tasks found (worktrees/ does not exist).")
        return
    manifests = sorted(wt_root.glob("*/workspace.json"))
    if not manifests:
        print("No dev tasks found under worktrees/.")
        return
    print(f"{'TASK':<18} {'PROFILE':<8} {'BRANCH':<22} {'OVERRIDES':<28} {'STATE'}")
    print("-" * 92)
    for mf in manifests:
        data = json.loads(mf.read_text(encoding="utf-8"))
        task = data["task"]
        prof = data.get("profile", "full")
        branch = data.get("branch", "-")
        ov = [*data.get("overrides", {}).keys(), *data.get("private_overrides", {}).keys()]
        dirty_repos = []
        for name, rel in {**data.get("overrides", {}), **data.get("private_overrides", {})}.items():
            p = root / rel
            if (p / ".git").exists() and git_is_dirty(p):
                dirty_repos.append(name)
        out_exists = any((root / "out/linux-x64" / p / "tasks" / task).is_dir() for p in ("full", "qa"))
        state = ("dirty:" + ",".join(dirty_repos) if dirty_repos else "clean") + (" | built" if out_exists else "")
        print(f"{task:<18} {prof:<8} {branch:<22} {','.join(ov) or '-':<28} {state}")


def checked_path(root: Path, path: Path, *, exists=True) -> Path:
    """Reject symlink traversal and anything outside the authorized root."""
    if not path.is_relative_to(root):
        raise RuntimeError(f"Path escapes workspace: {path}")
    rel = path.relative_to(root)
    if ".." in rel.parts:
        raise RuntimeError(f"Path escapes workspace: {path}")
    for parent in (path, *path.parents):
        if parent == root:
            break
        if parent.is_symlink():
            raise RuntimeError(f"Symlink not allowed in task path: {parent}")
    if exists and not path.exists():
        raise RuntimeError(f"Missing task path: {path}")
    return path


def checked_worktree(base: Path, dst: Path):
    """Only a registered linked worktree of the expected repository may be used."""
    if not (dst / ".git").is_file() or (dst / ".git").is_symlink():
        raise RuntimeError(f"Not a linked git worktree: {dst}")
    common = lambda p: Path(git_out(p, "rev-parse", "--path-format=absolute",
                                   "--git-common-dir")).resolve(strict=True)
    if common(dst) != common(base):
        raise RuntimeError(f"Wrong git common-dir: {dst}")
    if Path(git_out(dst, "rev-parse", "--show-toplevel")).resolve() != dst:
        raise RuntimeError(f"Wrong worktree root: {dst}")
    registered = git_out(base, "worktree", "list", "--porcelain").splitlines()
    if f"worktree {dst}" not in registered:
        raise RuntimeError(f"Unregistered git worktree: {dst}")


def checked_manifest(root, task, hdr210_src=None):
    builder.validate_task_name(task)
    task_dir = checked_path(root, root / "worktrees" / task)
    ws_file = checked_path(root, task_dir / "workspace.json")
    data = json.loads(ws_file.read_text(encoding="utf-8"))
    if data.get("schema") != 1 or data.get("task") != task:
        raise RuntimeError("Invalid task manifest")
    paths = {}
    for priv, field in ((False, "overrides"), (True, "private_overrides")):
        for name, rel in data.get(field, {}).items():
            if name not in (("hdr210",) if priv else PUBLIC_REPOS):
                raise RuntimeError("Unknown task override repository")
            dst = task_dir / name
            if rel != dst.relative_to(root).as_posix():
                raise RuntimeError(f"Override must be canonical task path: {name}")
            checked_path(root, dst)
            # External private repositories need caller authorization, never trust
            # an arbitrary common-dir read from a task's .git file.
            base = (hdr210_src or root / "src/hdr210-gpu") if priv else root / "src" / name
            base = base.resolve(strict=True)
            checked_worktree(base, dst)
            paths[name] = (base, dst)
    return data, paths


def ensure_removable(base, dst):
    name = base.name
    if name in ("mpv", "libplacebo"):
        _, lock, _ = builder.load_profile_lock("full")
        identity = builder.provenance.collect_sources(
            {name: dst}, lp_submodules=lock["libplacebo_submodules"])[name]
        if identity["dirty"]:
            raise RuntimeError(f"Nested source dirty; retain task worktree: {dst}")
        for rel, child in identity["nested"].items():
            if subprocess.run(["git", "-C", str(base / rel), "merge-base", "--is-ancestor",
                               child["head"], "HEAD"]).returncode != 0:
                raise RuntimeError(f"Nested commit not integrated into baseline; retain: {dst / rel}")
    # The generated detached application contract is the sole tracked edit
    # permitted in automatically materialized sources. Never discard an
    # edited contract implicitly: require explicit restoration first.
    if git_is_dirty(dst):
        raise RuntimeError(f"Uncommitted changes; retain task worktree: {dst}")
    # Require merged history; merely having a task branch/ref is insufficient.
    # For an old detached pinned source the same ancestry proof protects it.
    head = git_out(dst, "rev-parse", "HEAD")
    if subprocess.run(["git", "-C", str(base), "merge-base", "--is-ancestor",
                       head, "HEAD"]).returncode != 0:
        raise RuntimeError(f"Task commit not integrated into baseline; retain: {dst}")


def cmd_task_clean(a):
    root = a.root.resolve(strict=True)
    task = builder.validate_task_name(a.name)
    checked_path(root, root/"out/linux-x64/.build.lock", exists=False)
    with builder.acquire_build_lock(root, "task-clean", no_wait=True):
        if a.force:
            raise RuntimeError("--force cannot bypass task source preservation")
        data, paths = checked_manifest(root, task, a.hdr210_src)
        ws_dir = root / "worktrees" / task
        expected_names = {"workspace.json", *paths.keys()}
        if set(p.name for p in ws_dir.iterdir()) != expected_names:
            raise RuntimeError("Unexpected task workspace files; retain task for inspection")
        detached = []
        outputs = []
        for prof in ("qa", "full"):
            out = checked_path(root, root / "out/linux-x64" / prof / "tasks" / task, exists=False)
            if not out.exists():
                continue
            outputs.append(out)
            pinned = checked_path(root, out / "pinned-src", exists=False)
            candidates = [(out / "app-src", "yuplayer")]
            if pinned.exists():
                candidates += [(child, child.name) for child in pinned.iterdir()]
            for dst, name in candidates:
                if not dst.exists() and not dst.is_symlink():
                    continue
                checked_path(root, dst)
                if name not in ALLOWED_TASK_REPOS:
                    raise RuntimeError(f"Unexpected detached worktree: {dst}")
                base = ((a.hdr210_src or root / "src/hdr210-gpu") if name == "hdr210"
                        else root / "src" / name).resolve(strict=True)
                checked_worktree(base, dst)
                detached.append((base, dst))
        for base, dst in [*detached, *paths.values()]:
            ensure_removable(base, dst)
        if a.delete_branch:
            branch = data.get("branch")
            if not branch or branch in PROTECTED_BRANCHES:
                raise RuntimeError("Missing or protected task branch")
            for base, dst in paths.values():
                # A branch switched by the developer might now contain other
                # work; refuse instead of guessing which branch to delete.
                if git_out(dst, "branch", "--show-current") != branch:
                    raise RuntimeError(f"Task branch differs: {dst}")
        # Preflight complete. Stop at the first failure; never rmtree a
        # worktree if Git did not remove it successfully.
        for base, dst in [*detached, *paths.values()]:
            subprocess.run(["git", "-C", str(base), "worktree", "remove", str(dst)], check=True)
            if dst.exists():
                raise RuntimeError(f"Git left worktree in place: {dst}")
            print(f"Removed worktree: {dst}")
        for out in outputs:
            shutil.rmtree(out)
        # No blanket deletion of the workspace: unexpected user files survive.
        (ws_dir / "workspace.json").unlink()
        ws_dir.rmdir()
        if a.delete_branch:
            for base, _ in paths.values():
                subprocess.run(["git", "-C", str(base), "branch", "-d", branch], check=True)


def dispatch_task(a, raw_args):
    if not getattr(a, "task", None) or a.cmd not in ("build", "plan", "verify"):
        return False
    root = a.root.resolve(strict=True)
    _, paths = checked_manifest(root, a.task, getattr(a, "hdr210_src", None))
    selected = paths.get("mpv-winbuild", (None, root / "src/mpv-winbuild"))[1]
    script = checked_path(root, selected / "build.py")
    if script.resolve(strict=True) == Path(__file__).resolve(strict=True):
        return False
    subprocess.run([sys.executable, "-B", script, *raw_args, "--root", root], check=True)
    return True


def cmd_plan(a):
    root = a.root.resolve(strict=True)
    _, lock, _ = builder.load_profile_lock(a.profile)
    hdr210_src = a.hdr210_src.resolve(strict=True) if a.hdr210_src else None

    if a.task:
        ctx = builder.resolve_task_context(
            root, a.profile, a.task, lock,
            hdr210_src=hdr210_src, materialize=False, reconfigure=a.reconfigure,
        )
        rb = ctx["rebuild"]
        ov = ctx["overridden"]
        dr = ctx["drifted"]
        rows = []
        comp_repo = {
            "ffmpeg": "ffmpeg",
            "libplacebo": "libplacebo",
            "cb1": "cb1",
            "hdr210": "hdr210",
            "mpv-native": "mpv",
            "mpv-embedded": "mpv",
        }
        for comp, rkey in comp_repo.items():
            if rb[comp]:
                action = "REBUILD"
                if ov[rkey]:
                    reason = f"repo '{rkey}' overridden"
                elif dr[rkey]:
                    reason = f"pinned '{rkey}' differs from baseline"
                elif a.reconfigure:
                    reason = "--reconfigure"
                else:
                    reason = "upstream changed or baseline prefix missing"
            else:
                action = "REUSE baseline"
                reason = f"unchanged -> {ctx['prefixes'][comp].relative_to(root)}"
            rows.append({"module": comp, "action": action, "reason": reason})

        if ctx["engine_changed"]:
            rows.append({"module": "stage (embedded+native)", "action": "REBUILD",
                         "reason": f"task contract -> {ctx['task_out'].relative_to(root)}/stage"})
            if a.profile == "full":
                rows.append({"module": "standalone", "action": "REBUILD",
                             "reason": f"task contract -> {ctx['task_out'].relative_to(root)}/stage/standalone"})
            else:
                rows.append({"module": "standalone", "action": "SKIP", "reason": "qa profile"})
        else:
            rows.append({"module": "stage (embedded+native)", "action": "REUSE baseline",
                         "reason": f"no engine changes -> {ctx['stage_root'].relative_to(root)}"})
            rows.append({"module": "standalone", "action": "SKIP", "reason": "no engine changes"})

        app_reason = (
            f"overridden yuplayer ({ctx['workspace']['overrides']['yuplayer']})"
            if ov["yuplayer"]
            else f"isolated detached app-src -> {ctx['app_src'].relative_to(root)}"
        )
        rows.append({"module": "app (YU Player)", "action": "REBUILD", "reason": app_reason})

        report = {
            "target": f"task:{a.task}",
            "profile": a.profile,
            "branch": ctx["workspace"].get("branch"),
            "publishable": False,
            "engine_changed": ctx["engine_changed"],
            "ui_only_eligible": not any(ctx["rebuild"].values()),
            "task_out": str(ctx["task_out"]),
            "steps": rows,
        }
    else:
        baseline_out = (root / "out/linux-x64" / a.profile).resolve()
        rows = []
        for comp in ("ffmpeg", "libplacebo", "cb1", "hdr210", "mpv-native", "mpv-embedded"):
            ok = builder._baseline_prefix_sentinel(baseline_out, comp, lock)
            has_key = (baseline_out / "prefix" / comp / ".yu-install.key").is_file()
            rows.append({
                "module": comp,
                "action": "INCREMENTAL" if ok and not a.reconfigure else "BUILD",
                "reason": ("p4 key tracked" if has_key else "existing prefix (no p4 key yet)") if ok else "prefix missing",
            })
        rows.append({
            "module": "stage (embedded+native)",
            "action": "STAGE",
            "reason": str((baseline_out / "stage").relative_to(root)),
        })
        if a.profile == "full":
            rows.append({
                "module": "standalone",
                "action": "STAGE",
                "reason": str((baseline_out / "stage/standalone").relative_to(root)),
            })
        rows.append({
            "module": "app (YU Player)",
            "action": "BUILD",
            "reason": str((baseline_out / "app").relative_to(root)),
        })
        report = {
            "target": "baseline",
            "profile": a.profile,
            "publishable": a.profile == "full",
            "out_dir": str(baseline_out),
            "steps": rows,
        }

    if a.json:
        print(json.dumps(report, indent=2, ensure_ascii=False))
        return

    print(f"Plan: target={report['target']} profile={report['profile']} publishable={report['publishable']}")
    print(f"{'MODULE':<26} {'ACTION':<16} {'DETAIL'}")
    print("-" * 88)
    for row in report["steps"]:
        print(f"{row['module']:<26} {row['action']:<16} {row['reason']}")


def cmd_build(a):
    root = a.root.resolve(strict=True)
    cmd = [
        sys.executable, "-B", str(HDR210_DIR / "build-cb1-linux.py"),
        "--root", str(root),
        "--profile", a.profile,
        "--stage", a.stage,
        "--jobs", str(a.jobs),
        "--ccache", a.ccache,
    ]
    if a.task:
        cmd.extend(["--task", a.task])
    if a.ui_only:
        cmd.append("--ui-only")
    if a.skip_app:
        cmd.append("--skip-app")
    if a.reconfigure:
        cmd.append("--reconfigure")
    if a.no_shader_cache:
        cmd.append("--no-shader-cache")
    if a.no_wait:
        cmd.append("--no-wait")
    if a.hdr210_src:
        cmd.extend(["--hdr210-src", str(a.hdr210_src.resolve(strict=True))])
    if a.run_core_tests:
        cmd.append("--run-core-tests")
    subprocess.run(cmd, check=True)


def cmd_verify(a):
    root = a.root.resolve(strict=True)
    checked_path(root, root/"out/linux-x64/.build.lock", exists=False)
    with builder.acquire_build_lock(root, "verify", no_wait=True):
        return _cmd_verify(a)


def _cmd_verify(a):
    root = a.root.resolve(strict=True)
    _, lock, _ = builder.load_profile_lock(a.profile)
    clean = builder.clean_loader_env()
    sdk_script = (root / "src/yuplayer/scripts/linux/cb1_sdk.py").resolve(strict=True)
    standalone_script = (HDR210_DIR / "linux_cb1_standalone.py").resolve(strict=True)

    common = builder.receipts.workspace_inputs(root, profile=a.profile,
        lock_path=builder.load_profile_lock(a.profile)[0], options=builder.default_build_options())

    def verify_provenance(out, paths, prefixes, *, ctx=None):
        # A successful ABI load alone must not be called a trustworthy build.
        # Verify the actual selected sources, component receipts, dependency/
        # toolchain identities, stage closures and final artifact hashes too.
        for comp in builder.receipts.COMPONENTS:
            owner = (ctx["baseline_out"] if ctx and not ctx["rebuild"][comp] else out)
            builder.receipts.verify_component(owner, comp, profile=a.profile, common=common,
                paths=paths, prefixes=prefixes, lp_submodules=lock["libplacebo_submodules"])
        owner = ctx["baseline_out"] if ctx and ctx["reuse_baseline_stage"] else out
        builder.verify_stage_receipts(owner, paths, prefixes, a.profile, common, lock,
                                      task=None if owner!=out else a.task)
        sources = builder.receipts.all_sources(paths, lock["libplacebo_submodules"])
        for stage, artifact in (("app",out/"app"),("standalone",out/"stage/standalone")):
            if artifact.is_dir():
                inputs = builder.receipts.stage_inputs(common,prefixes,task=a.task,app=stage=="app",
                            stage_root=owner/"stage",app_dir=paths["yuplayer"],root=root)
                builder.provenance.verify_receipt(out/"receipts"/(stage+".json"),
                    profile=a.profile, stage=stage, sources=sources,inputs=inputs,
                    artifact_root=artifact,require_clean=not a.task)

    if a.task:
        ctx = builder.resolve_task_context(root, a.profile, a.task, lock, materialize=False,
                                            hdr210_src=a.hdr210_src, common_inputs=common)
        task_out = ctx["task_out"]
        paths = builder.publish_source_paths(root,ctx["src"],ctx["hdr210_src"],ctx["app_src"])
        verify_provenance(task_out,paths,ctx["prefixes"],ctx=ctx)
        task_app = ctx["app_src"]
        if task_app.exists():
            sdk_script = (task_app / "scripts/linux/cb1_sdk.py").resolve(strict=True)
        tc_path = task_out / "task-contract.json"
        use_tc = ctx["engine_changed"]
        extra = []
        if use_tc:
            if not tc_path.is_file():
                raise SystemExit(f"Missing task contract: {tc_path} (run build first)")
            extra = ["--task-contract", str(tc_path)]
            clean["YU_TASK_CONTRACT"] = str(tc_path)
            if not (task_out / "stage/embedded").is_dir() or not (task_out / "stage/native").is_dir():
                raise SystemExit("Missing task SDK stage; build it before verification")
            if (task_out / "stage/embedded").is_dir():
                builder.run(sys.executable, "-B", sdk_script, "verify",
                            task_out / "stage/embedded", "embedded", "--profile", a.profile, *extra, env=clean)
            if (task_out / "stage/native").is_dir():
                builder.run(sys.executable, "-B", sdk_script, "verify",
                            task_out / "stage/native", "native", "--profile", a.profile, *extra, env=clean)
            if (task_out / "stage/standalone").is_dir():
                st_cmd = [sys.executable, "-B", standalone_script, "verify",
                          task_out / "stage/standalone", "--profile", a.profile, *extra]
                if a.no_abi:
                    st_cmd.append("--no-abi")
                builder.run(*st_cmd, env=clean)
        else:
            print(f"[verify] task '{a.task}' is UI-only; engine SDKs reused from baseline ({ctx['stage_root']})")

        app_out = task_out / "app"
        if app_out.is_dir():
            marker = app_out / ".yu-dev-task.json"
            if not marker.is_file():
                raise SystemExit(f"Task app missing non-publishable marker: {marker}")
            meta = json.loads(marker.read_text(encoding="utf-8"))
            if meta.get("dev_task") != a.task or meta.get("publishable") is not False:
                raise SystemExit(f"Invalid task marker in {marker}")
            builder.run(sys.executable, "-B", sdk_script, "verify",
                        app_out, "installed", "--profile", a.profile, *extra, env=clean)
            builder.run(sys.executable, "-B", sdk_script, "verify",
                        app_out / "data/hdr210-vulkan", "native", "--profile", a.profile, *extra, env=clean)
        elif not use_tc:
            raise SystemExit(f"Task app not built yet at {app_out}")
        print(f"VERIFY PASS: task={a.task} profile={a.profile} (dev_task, non-publishable)")
    else:
        out_dir = (root / "out/linux-x64" / a.profile).resolve(strict=True)
        paths = builder.publish_source_paths(root,builder.check_source(root,lock),
                          builder.resolve_private_source(root,a.hdr210_src),root/"src/yuplayer")
        verify_provenance(out_dir,paths,{comp:out_dir/"prefix"/comp for comp in builder.receipts.COMPONENTS})
        builder.run(sys.executable, "-B", sdk_script, "verify",
                    out_dir / "stage/embedded", "embedded", "--profile", a.profile, env=clean)
        builder.run(sys.executable, "-B", sdk_script, "verify",
                    out_dir / "stage/native", "native", "--profile", a.profile, env=clean)
        if (out_dir / "stage/standalone").is_dir():
            st_cmd = [sys.executable, "-B", standalone_script, "verify",
                      out_dir / "stage/standalone", "--profile", a.profile]
            if a.no_abi:
                st_cmd.append("--no-abi")
            builder.run(*st_cmd, env=clean)
        if (out_dir / "app").is_dir():
            builder.run(sys.executable, "-B", sdk_script, "verify",
                        out_dir / "app", "installed", "--profile", a.profile, env=clean)
            builder.run(sys.executable, "-B", sdk_script, "verify",
                        out_dir / "app/data/hdr210-vulkan", "native", "--profile", a.profile, env=clean)
        print(f"VERIFY PASS: baseline profile={a.profile}")


def cmd_publish(a):
    if a.task:
        raise SystemExit(
            f"Publish gate REJECTED: formal release from dev task '{a.task}' is forbidden. "
            "Merge changes into clean baseline src/ first."
        )
    if a.profile != "full":
        raise SystemExit("Publish gate REJECTED: --publish is only permitted for --profile full")
    root = a.root.resolve(strict=True)
    cmd = [
        sys.executable, "-B", str(HDR210_DIR / "build-cb1-linux.py"),
        "--root", str(root),
        "--profile", "full",
        "--stage", "publish",
        "--publish-targets", a.targets,
    ]
    if a.hdr210_src:
        cmd.extend(["--hdr210-src", str(a.hdr210_src.resolve(strict=True))])
    if a.no_wait:
        cmd.append("--no-wait")
    subprocess.run(cmd, check=True)


def main():
    root_default = default_root()
    p = argparse.ArgumentParser(description=__doc__)
    sub = p.add_subparsers(dest="cmd", required=True)

    # task subcommands
    t = sub.add_parser("task", help="manage multi-repo development task worktrees")
    tsub = t.add_subparsers(dest="task_cmd", required=True)

    tc = tsub.add_parser("create", help="create a new task worktree and workspace.json")
    tc.add_argument("name", help="short task identifier (e.g. dv-seek, ui-opt)")
    tc.add_argument("--repos", required=True,
                    help=f"comma-separated repos to checkout as worktrees ({','.join(ALLOWED_TASK_REPOS)})")
    tc.add_argument("--branch", help="shared branch name (default: feat/<name>)")
    tc.add_argument("--profile", choices=("qa", "full"), default="full")
    tc.add_argument("--hdr210-src", type=Path, help="external private HDR210 source repo path")
    tc.add_argument("--root", type=Path, default=root_default)

    tl = tsub.add_parser("list", help="list existing dev tasks")
    tl.add_argument("--root", type=Path, default=root_default)

    tcl = tsub.add_parser("clean", help="safely remove task worktrees and task build outputs")
    tcl.add_argument("name", help="task name to clean")
    tcl.add_argument("--force", action="store_true", help=argparse.SUPPRESS)
    tcl.add_argument("--hdr210-src", type=Path)
    tcl.add_argument("--delete-branch", action="store_true", help="also delete local task branch in touched repos")
    tcl.add_argument("--root", type=Path, default=root_default)

    # plan
    pl = sub.add_parser("plan", help="show DAG reuse vs rebuild plan without building")
    pl.add_argument("--task", help="dev task name (omit for baseline)")
    pl.add_argument("--profile", choices=("qa", "full"), default="full")
    pl.add_argument("--hdr210-src", type=Path)
    pl.add_argument("--reconfigure", action="store_true")
    pl.add_argument("--json", action="store_true")
    pl.add_argument("--root", type=Path, default=root_default)

    # build
    b = sub.add_parser("build", help="build baseline or isolated dev task")
    b.add_argument("--task", help="dev task name (omit for baseline)")
    b.add_argument("--profile", choices=("qa", "full"), default="full")
    b.add_argument("--stage", default="all",
                   choices=("deps", "libplacebo", "core", "hdr210", "mpv", "embedded",
                            "preflight", "stage", "standalone", "app", "all"))
    b.add_argument("--ui-only", action="store_true", help="UI-only incremental Flutter build")
    b.add_argument("--skip-app", action="store_true")
    b.add_argument("--jobs", type=int, default=0)
    b.add_argument("--ccache", choices=("auto", "on", "off"), default="auto")
    b.add_argument("--no-shader-cache", action="store_true")
    b.add_argument("--reconfigure", action="store_true")
    b.add_argument("--no-wait", action="store_true")
    b.add_argument("--hdr210-src", type=Path)
    b.add_argument("--run-core-tests", action="store_true")
    b.add_argument("--root", type=Path, default=root_default)

    # verify
    v = sub.add_parser("verify", help="verify baseline or dev task runtime closure & ABI")
    v.add_argument("--task", help="dev task name (omit for baseline)")
    v.add_argument("--profile", choices=("qa", "full"), default="full")
    v.add_argument("--no-abi", action="store_true")
    v.add_argument("--hdr210-src", type=Path)
    v.add_argument("--root", type=Path, default=root_default)

    # publish
    pub = sub.add_parser("publish", help="run formal release packaging gate (clean full baseline ONLY)")
    pub.add_argument("--task", help="always rejected (formal publish forbids dev tasks)")
    pub.add_argument("--profile", choices=("qa", "full"), default="full")
    pub.add_argument("--targets", default="app,standalone")
    pub.add_argument("--hdr210-src", type=Path)
    pub.add_argument("--no-wait", action="store_true")
    pub.add_argument("--root", type=Path, default=root_default)

    a = p.parse_args()
    if dispatch_task(a, sys.argv[1:]):
        return
    if a.cmd == "task":
        if a.task_cmd == "create":
            cmd_task_create(a)
        elif a.task_cmd == "list":
            cmd_task_list(a)
        elif a.task_cmd == "clean":
            cmd_task_clean(a)
    elif a.cmd == "plan":
        cmd_plan(a)
    elif a.cmd == "build":
        cmd_build(a)
    elif a.cmd == "verify":
        cmd_verify(a)
    elif a.cmd == "publish":
        cmd_publish(a)


if __name__ == "__main__":
    main()
