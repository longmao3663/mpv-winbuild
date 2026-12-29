#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Unified Linux CLI facade for baseline & multi-repo worktree dev tasks (P4.5).

Commands:
  build.py task create <name> --repos <csv> [--branch feat/<name>] [--profile full|qa]
  build.py task list
  build.py task clean <name> [--force] [--delete-branch]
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
    cand = HERE.parents[1]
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

    ws_dir = root / "worktrees" / task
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


def _remove_worktree(base_repo: Path | None, dst: Path, *, force: bool = False):
    if base_repo and base_repo.is_dir():
        cmd = ["git", "-C", str(base_repo), "worktree", "remove"]
        if force:
            cmd.append("--force")
        cmd.append(str(dst))
        rc = subprocess.run(cmd).returncode
        if rc != 0 and force and dst.exists():
            shutil.rmtree(dst, ignore_errors=True)
        subprocess.run(["git", "-C", str(base_repo), "worktree", "prune"],
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    elif dst.exists():
        shutil.rmtree(dst)


def _resolve_git_common_repo(worktree_dir: Path) -> Path | None:
    if not (worktree_dir / ".git").exists():
        return None
    try:
        common = git_out(worktree_dir, "rev-parse", "--git-common-dir")
        common_path = Path(common)
        if not common_path.is_absolute():
            common_path = (worktree_dir / common_path).resolve()
        return common_path.parent
    except subprocess.CalledProcessError:
        return None


def cmd_task_clean(a):
    root = a.root.resolve(strict=True)
    task = builder.validate_task_name(a.name)
    ws_dir = root / "worktrees" / task
    ws_file = ws_dir / "workspace.json"
    if not ws_dir.exists():
        raise SystemExit(f"Task directory not found: {ws_dir}")
    data = json.loads(ws_file.read_text(encoding="utf-8")) if ws_file.is_file() else {}
    branch = data.get("branch")
    all_overrides = {**data.get("overrides", {}), **data.get("private_overrides", {})}

    if not a.force:
        dirty = []
        for repo_name, rel in all_overrides.items():
            p = root / rel
            if p.exists() and (p / ".git").exists() and git_is_dirty(p):
                dirty.append(f"{repo_name} ({rel})")
        if dirty:
            raise SystemExit(
                "Refusing to clean task with uncommitted changes:\n  - "
                + "\n  - ".join(dirty)
                + "\nCommit/stash your changes or re-run with --force."
            )

    # 1) Remove detached worktrees under out/linux-x64/{qa,full}/tasks/<task>/
    for prof in ("qa", "full"):
        task_out = root / "out/linux-x64" / prof / "tasks" / task
        if not task_out.exists():
            continue
        for sub in [task_out / "app-src", *sorted((task_out / "pinned-src").glob("*"))]:
            if sub.exists():
                base_repo = _resolve_git_common_repo(sub)
                _remove_worktree(base_repo, sub, force=True)
        shutil.rmtree(task_out, ignore_errors=True)
        print(f"Removed task outputs: {task_out}")

    # 2) Remove overridden repo worktrees under worktrees/<task>/
    touched_bases = []
    for repo_name, rel in all_overrides.items():
        dst = (root / rel).resolve()
        base_repo = _resolve_git_common_repo(dst)
        if base_repo:
            touched_bases.append((repo_name, base_repo))
        if dst.exists():
            _remove_worktree(base_repo, dst, force=a.force)
            print(f"Removed worktree: {dst}")

    shutil.rmtree(ws_dir, ignore_errors=True)
    print(f"Removed task workspace: {ws_dir}")

    # 3) Optionally delete task branches
    if a.delete_branch and branch and branch not in PROTECTED_BRANCHES:
        flag = "-D" if a.force else "-d"
        for repo_name, base_repo in touched_bases:
            if git_branch_exists(base_repo, branch):
                rc = subprocess.run(["git", "-C", str(base_repo), "branch", flag, branch]).returncode
                if rc == 0:
                    print(f"Deleted branch '{branch}' in {repo_name}")
                else:
                    print(f"Warning: kept unmerged branch '{branch}' in {repo_name} (pass --force to delete)")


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
            "ui_only_eligible": not ctx["engine_changed"],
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
    _, lock, _ = builder.load_profile_lock(a.profile)
    clean = builder.clean_loader_env()
    sdk_script = (root / "src/yuplayer/scripts/linux/cb1_sdk.py").resolve(strict=True)
    standalone_script = (HDR210_DIR / "linux_cb1_standalone.py").resolve(strict=True)

    if a.task:
        ctx = builder.resolve_task_context(root, a.profile, a.task, lock, materialize=False)
        task_out = ctx["task_out"]
        tc_path = task_out / "task-contract.json"
        use_tc = ctx["engine_changed"]
        extra = []
        if use_tc:
            if not tc_path.is_file():
                raise SystemExit(f"Missing task contract: {tc_path} (run build first)")
            extra = ["--task-contract", str(tc_path)]
            clean["YU_TASK_CONTRACT"] = str(tc_path)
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
    if a.allow_dirty:
        cmd.append("--allow-dirty")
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
    tcl.add_argument("--force", action="store_true", help="remove even if worktree has uncommitted changes")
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
    v.add_argument("--root", type=Path, default=root_default)

    # publish
    pub = sub.add_parser("publish", help="run formal release packaging gate (clean full baseline ONLY)")
    pub.add_argument("--task", help="always rejected (formal publish forbids dev tasks)")
    pub.add_argument("--profile", choices=("qa", "full"), default="full")
    pub.add_argument("--targets", default="app,standalone")
    pub.add_argument("--hdr210-src", type=Path)
    pub.add_argument("--allow-dirty", action="store_true")
    pub.add_argument("--no-wait", action="store_true")
    pub.add_argument("--root", type=Path, default=root_default)

    a = p.parse_args()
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
