"""Unit tests for controlled signed physical-trial candidate gate (P5B / P5-04)."""
import hashlib
import json
from pathlib import Path
import tempfile
import unittest

import windows_trial_gate as gate


def _sha(p: Path) -> str:
    return hashlib.sha256(p.read_bytes()).hexdigest()


def _make_candidate(root: Path, *, manifest_profile: str = "controlled_trial", qa_marker: bool = False):
    worker = root / "mpv.exe"
    guardian = root / "yu-display-guardian.exe"
    manifest = root / "worker-manifest.json"
    worker.write_bytes(b"worker-bin-v1")
    guardian.write_bytes(b"guardian-bin-v1")
    manifest.write_text(
        json.dumps({"profile": manifest_profile, "qa_only": manifest_profile == "qa"}),
        encoding="utf-8",
    )
    if qa_marker:
        marker = root / "data/windows-dv/native-qa-sdk.json"
        marker.parent.mkdir(parents=True, exist_ok=True)
        marker.write_text("{}", encoding="utf-8")
    return {
        "schema": 1,
        "kind": "yu-controlled-signed-trial-gate",
        "build_profile": "controlled_trial",
        "signature_verified": True,
        "signer_identity": "CN=YU Lab Controlled Trial",
        "worker_sha256": _sha(worker),
        "guardian_sha256": _sha(guardian),
        "manifest_sha256": _sha(manifest),
        "endpoint_allowlist": ["sony-a80k-edid-sha256", "jbl-avr1000-edid-sha256"],
        "recovery_owner": "qa-lead",
        "stop_plan": "Run stop_restore, verify double readback, else RecoveryPending",
        "qa_marker_present": False,
        "source_build_receipt_sha256": "a" * 64,
    }


class WindowsTrialGateTest(unittest.TestCase):
    def test_valid_controlled_trial_never_grants_full_release(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            gm = _make_candidate(root)
            res = gate.evaluate_trial_gate(root, gm)
            self.assertTrue(res["ok"])
            self.assertTrue(res["controlled_trial_allowed"])
            self.assertTrue(res["physical_output_allowed"])
            self.assertFalse(res["offscreen_only"])
            self.assertFalse(res["full_release_qualified"])

    def test_qa_marker_on_disk_blocks_masquerade(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            gm = _make_candidate(root, qa_marker=True)
            res = gate.evaluate_trial_gate(root, gm)
            self.assertFalse(res["ok"])
            self.assertTrue(res["offscreen_only"])
            self.assertFalse(res["physical_output_allowed"])
            self.assertIn("qa_marker", res["reason"])

    def test_stripped_qa_marker_still_caught_by_worker_manifest(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            gm = _make_candidate(root, manifest_profile="qa", qa_marker=False)
            res = gate.evaluate_trial_gate(root, gm)
            self.assertFalse(res["ok"])
            self.assertTrue(res["offscreen_only"])
            self.assertIn("qa_marker_stripped", res["reason"])

    def test_unsigned_build_forced_offscreen(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            gm = _make_candidate(root)
            gm["signature_verified"] = False
            res = gate.evaluate_trial_gate(root, gm)
            self.assertFalse(res["ok"])
            self.assertTrue(res["offscreen_only"])
            self.assertEqual(res["reason"], "signature_not_verified")

    def test_tampered_worker_sha_rejected(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            gm = _make_candidate(root)
            (root / "mpv.exe").write_bytes(b"tampered")
            res = gate.evaluate_trial_gate(root, gm)
            self.assertFalse(res["ok"])
            self.assertTrue(res["offscreen_only"])
            self.assertEqual(res["reason"], "worker_sha256_mismatch")

    def test_missing_endpoint_allowlist_or_stop_plan_rejected(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            gm = _make_candidate(root)
            gm["endpoint_allowlist"] = []
            res = gate.evaluate_trial_gate(root, gm)
            self.assertFalse(res["ok"])
            self.assertEqual(res["reason"], "missing_or_empty_endpoint_allowlist")

            gm2 = _make_candidate(root)
            gm2["stop_plan"] = ""
            res2 = gate.evaluate_trial_gate(root, gm2)
            self.assertFalse(res2["ok"])
            self.assertEqual(res2["reason"], "missing_stop_plan")

    def test_qa_profile_forced_offscreen(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            gm = _make_candidate(root)
            gm["build_profile"] = "qa"
            gm["qa_marker_present"] = True
            res = gate.evaluate_trial_gate(root, gm)
            self.assertFalse(res["ok"])
            self.assertTrue(res["offscreen_only"])


if __name__ == "__main__":
    unittest.main()
