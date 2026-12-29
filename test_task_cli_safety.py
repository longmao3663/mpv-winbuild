#!/usr/bin/env python3
"""Regression tests for workspace safety. Only synthetic temporary repositories."""
import importlib.util
import argparse
from pathlib import Path
import subprocess
import tempfile
import unittest
from unittest.mock import patch
import json

spec = importlib.util.spec_from_file_location("yu_cli", Path(__file__).with_name("build.py"))
cli = importlib.util.module_from_spec(spec)
spec.loader.exec_module(cli)

class SafetyTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name).resolve()
        self.task = "unit-task"
        self.base = self.root / "src/mpv-winbuild"
        self.dst = self.root / "worktrees" / self.task / "mpv-winbuild"
        self.base.mkdir(parents=True)
        self.git(self.base, "init", "-q", "-b", "br_dev_dv")
        self.git(self.base, "config", "user.email", "unit@example.invalid")
        self.git(self.base, "config", "user.name", "Unit")
        (self.base / "build.py").write_text("# unit\n")
        self.git(self.base, "add", ".")
        self.git(self.base, "commit", "-qm", "base")
        self.git(self.base, "worktree", "add", "-qb", "feat/unit-task", str(self.dst))
        self.manifest = self.dst.parent / "workspace.json"
        self.write_manifest()
        self.args = argparse.Namespace(root=self.root, name=self.task, force=False,
                                       delete_branch=False, hdr210_src=None)

    def git(self, cwd, *args):
        return subprocess.check_output(["git", "-C", str(cwd), *args], text=True)

    def write_manifest(self, override=None):
        self.manifest.write_text(json.dumps({"schema": 1, "task": self.task,
            "branch": "feat/unit-task",
            "overrides": {"mpv-winbuild": override or self.dst.relative_to(self.root).as_posix()},
            "private_overrides": {}}))

    def test_manifest_escape_rejected(self):
        self.write_manifest("src/mpv-winbuild")
        with self.assertRaisesRegex(RuntimeError, "canonical"):
            cli.cmd_task_clean(self.args)
        self.assertTrue(self.base.exists())
        self.assertTrue(self.dst.exists())

    def test_symlink_rejected(self):
        outside = self.root / "outside"
        outside.mkdir()
        alias = self.root / "linked"
        alias.symlink_to(outside, target_is_directory=True)
        with self.assertRaisesRegex(RuntimeError, "Symlink"):
            cli.checked_path(self.root, alias / "file", exists=False)

    def test_clean_unmerged_and_dirty_refused(self):
        marker = self.dst / "new"
        marker.write_text("keep")
        for force in (False, True):
            self.args.force = force
            with self.assertRaises(RuntimeError):
                cli.cmd_task_clean(self.args)
            self.assertTrue(marker.exists())
        self.args.force = False
        self.git(self.dst, "add", ".")
        self.git(self.dst, "commit", "-qm", "not merged")
        with self.assertRaisesRegex(RuntimeError, "not integrated"):
            cli.cmd_task_clean(self.args)
        self.assertTrue(marker.exists())

    def test_clean_stops_on_git_failure(self):
        original = subprocess.run
        def fail(cmd, *args, **kwargs):
            if "worktree" in cmd and "remove" in cmd:
                raise subprocess.CalledProcessError(1, cmd)
            return original(cmd, *args, **kwargs)
        with patch.object(cli.subprocess, "run", side_effect=fail):
            with self.assertRaises(subprocess.CalledProcessError):
                cli.cmd_task_clean(self.args)
        self.assertTrue(self.manifest.exists())
        self.assertTrue(self.dst.exists())

    def test_clean_active_build(self):
        with cli.builder.acquire_build_lock(self.root, "unit-active", no_wait=True):
            with self.assertRaisesRegex(RuntimeError, "Another build"):
                cli.cmd_task_clean(self.args)
        self.assertTrue(self.dst.exists())

    def test_dispatch_selected_override(self):
        args = argparse.Namespace(cmd="build", task=self.task, root=self.root, hdr210_src=None)
        validated = cli.checked_manifest(self.root, self.task)
        with patch.object(cli, "checked_manifest", return_value=validated), patch.object(cli.subprocess, "run") as run:
            self.assertTrue(cli.dispatch_task(args, ["build", "--task", self.task]))
            command = run.call_args.args[0]
            self.assertEqual(command[2], self.dst / "build.py")
            self.assertEqual(command[-2:], ["--root", self.root])

    def test_output_symlink_rejected(self):
        baseline = self.root / "out/linux-x64/full"
        baseline.mkdir(parents=True)
        (baseline / "tasks").mkdir()
        (baseline / "tasks" / self.task).symlink_to(baseline, target_is_directory=True)
        with self.assertRaisesRegex(RuntimeError, "Symlink"):
            cli.builder.validate_output_paths(self.root, baseline / "tasks" / self.task)

    def test_existing_nested_directory_preserved(self):
        nested = self.dst / "nested"
        nested.mkdir()
        (nested / "valuable").write_text("do not remove")
        with self.assertRaisesRegex(RuntimeError, "not empty"):
            cli.builder.ensure_nested_repo(self.base, nested, "bad-revision", self.root)
        self.assertTrue((nested/"valuable").exists())

    def test_pinned_mismatch_retains_checkout(self):
        with self.assertRaisesRegex(RuntimeError, "Existing pinned source differs"):
            cli.builder.ensure_detached_worktree(self.base, self.dst, "different",
                kind="mpv-winbuild", root=self.root, lock={"libplacebo_submodules":[]})
        self.assertTrue((self.dst/".git").exists())

    def test_clean_merged_success(self):
        cli.cmd_task_clean(self.args)
        self.assertFalse(self.dst.exists())
        self.assertTrue(self.base.exists())

if __name__ == "__main__":
    unittest.main()
