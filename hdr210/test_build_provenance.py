import json
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

import build_provenance as p


class ProvenanceTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.repo = self.root / "repo"
        self.init_repo(self.repo)

    def git(self, repo, *args):
        return subprocess.check_output(["git", "-C", str(repo), *args],
                                       stderr=subprocess.STDOUT)

    def init_repo(self, repo):
        repo.mkdir()
        self.git(repo, "init", "-q")
        self.git(repo, "config", "user.name", "Provenance Test")
        self.git(repo, "config", "user.email", "test@example.invalid")
        self.git(repo, "config", "core.filemode", "true")
        (repo / "source.bin").write_bytes(b"\x00\xffinitial")
        self.git(repo, "add", ".")
        self.git(repo, "commit", "-qm", "initial")

    def test_binary_staged_versus_worktree(self):
        clean = p.source_identity(self.repo)
        self.assertFalse(clean["dirty"])
        (self.repo/"source.bin").write_bytes(b"\x00\xffstaged")
        self.git(self.repo, "add", "source.bin")
        staged = p.source_identity(self.repo)
        (self.repo/"source.bin").write_bytes(b"\x00\xffworking")
        working = p.source_identity(self.repo)
        self.assertTrue(staged["dirty"])
        self.assertEqual(staged["staged_sha256"], working["staged_sha256"])
        self.assertNotEqual(staged["working_sha256"], working["working_sha256"])
        self.assertNotEqual(staged["fingerprint"], working["fingerprint"])

    def test_untracked_bytes_and_symlink(self):
        f = self.repo / "new file\nline.c"
        f.write_bytes(b"first")
        a = p.source_identity(self.repo)
        f.write_bytes(b"other")
        b = p.source_identity(self.repo)
        self.assertTrue(a["dirty"])
        self.assertNotEqual(a["fingerprint"], b["fingerprint"])
        link = self.repo / "new-link"
        link.symlink_to(f.name)
        c = p.source_identity(self.repo)
        self.assertEqual(c["untracked"]["new-link"]["target"], f.name)
        link.unlink()
        link.symlink_to("missing")
        self.assertNotEqual(c["fingerprint"], p.source_identity(self.repo)["fingerprint"])

    def test_exact_generated_wrapper_only(self):
        wrapper = self.repo / "meson.build"
        wrapper.write_text("expected")
        allowed = {"meson.build": p.sha256_file(wrapper)}
        self.assertFalse(p.source_identity(self.repo, allowed_untracked=allowed)["dirty"])
        wrapper.write_text("tampered")
        self.assertTrue(p.source_identity(self.repo, allowed_untracked=allowed)["dirty"])

    def test_nested_gitlink_dirty_and_missing(self):
        nested = self.root / "module"
        self.init_repo(nested)
        self.git(self.repo, "-c", "protocol.file.allow=always", "submodule", "add",
                 str(nested), "nested")
        self.git(self.repo, "commit", "-qm", "submodule")
        a = p.source_identity(self.repo)
        self.assertFalse(a["dirty"])
        path = self.repo / "nested"
        (path / "untracked").write_text("input")
        b = p.source_identity(self.repo)
        self.assertTrue(b["dirty"])
        self.assertTrue(b["nested"]["nested"]["dirty"])
        self.assertNotEqual(a["fingerprint"], b["fingerprint"])
        self.git(self.repo, "submodule", "deinit", "-f", "nested")
        with self.assertRaises(RuntimeError):
            p.source_identity(self.repo)

    def test_receipt_exact_inventory_source_and_config(self):
        artifacts = self.root / "out"
        artifacts.mkdir()
        (artifacts / "app").write_text("app from A")
        (artifacts / "app").chmod(0o755)
        receipt = self.root / "receipts" / "app.json"
        kwargs = {"profile": "full", "stage": "app", "artifact_root": artifacts,
                  "sources": {"yuplayer": p.source_identity(self.repo)},
                  "inputs": {"compiler": "a", "flags": ["x"]}}
        p.write_receipt(receipt, **kwargs)
        p.verify_receipt(receipt, require_clean=True, **kwargs)
        with self.assertRaisesRegex(RuntimeError, "inputs"):
            p.verify_receipt(receipt, **{**kwargs, "inputs": {"compiler": "b"}})
        (artifacts / "app").chmod(0o644)
        with self.assertRaisesRegex(RuntimeError, "artifacts"):
            p.verify_receipt(receipt, **kwargs)
        (artifacts / "app").chmod(0o755)
        (artifacts / "foreign").write_text("unexpected")
        with self.assertRaisesRegex(RuntimeError, "artifacts"):
            p.verify_receipt(receipt, **kwargs)
        (artifacts / "foreign").unlink()
        self.git(self.repo, "commit", "--allow-empty", "-qm", "B same tree")
        with self.assertRaisesRegex(RuntimeError, "sources"):
            p.verify_receipt(receipt, require_clean=True, **{
                **kwargs, "sources": {"yuplayer": p.source_identity(self.repo)}})
        (self.repo/"unexpected.c").write_text("bad")
        with self.assertRaisesRegex(RuntimeError, "Dirty"):
            p.verify_receipt(receipt, require_clean=True, **{
                **kwargs, "sources": {"yuplayer": p.source_identity(self.repo)}})

    def test_receipt_rejects_inside_artifact_root(self):
        self.init_repo(self.root / "other")
        with self.assertRaisesRegex(RuntimeError, "outside"):
            p.write_receipt(self.root / "other" / "receipt.json", profile="qa",
                            stage="test", sources={}, inputs={},
                            artifact_root=self.root / "other")


if __name__ == "__main__":
    unittest.main()
