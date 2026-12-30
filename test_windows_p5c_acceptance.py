"""Unit tests for Windows P5C dual-topology acceptance validator (P5-05)."""
import hashlib
import json
from pathlib import Path
import tempfile
import unittest

import windows_p5c_acceptance as p5c


def _sha(p: Path) -> str:
    return hashlib.sha256(p.read_bytes()).hexdigest()


def _make_trial_candidate(root: Path) -> dict:
    worker = root / "mpv.exe"
    guardian = root / "yu-display-guardian.exe"
    manifest = root / "worker-manifest.json"
    worker.write_bytes(b"worker-p5c")
    guardian.write_bytes(b"guardian-p5c")
    manifest.write_text(json.dumps({"profile": "controlled_trial", "qa_only": False}), encoding="utf-8")
    return {
        "schema": 1,
        "kind": "yu-controlled-signed-trial-gate",
        "build_profile": "controlled_trial",
        "signature_verified": True,
        "signer_identity": "CN=YU Lab P5C Trial",
        "worker_sha256": _sha(worker),
        "guardian_sha256": _sha(guardian),
        "manifest_sha256": _sha(manifest),
        "endpoint_allowlist": ["direct_sony_a80k", "avr_jbl_avr1000"],
        "recovery_owner": "qa-lead",
        "stop_plan": "Stop, restore, double readback, else RecoveryPending",
        "qa_marker_present": False,
        "source_build_receipt_sha256": "b" * 64,
    }


def _make_w05_trace(verdict: str = "restored_exact", fail_step: str | None = None) -> dict:
    steps = []
    t = 1000
    for name in p5c.REQUIRED_W05_STEPS:
        ok = name != fail_step
        steps.append({
            "step": name,
            "start_monotonic_us": t,
            "end_monotonic_us": t + 50,
            "ok": ok,
            "failure_reason": None if ok else "simulated_failure",
        })
        t += 100
    return {
        "active": True,
        "media_exit_outcome": "eof",
        "desktop_recovery_verdict": verdict,
        "recovery_owner": "worker",
        "steps": steps,
    }


def _make_run(desktop: str) -> dict:
    return {
        "initial_desktop": desktop,
        "total_frames": 10000,
        "passed_w04_8660_checkpoint": True,
        "audio_deadline_errors": 0,
        "tolerance_relaxed": False,
        "audio_deadline_budget_ms": 120.0,
        "eof_reached": True,
        "reopen_passed": True,
        "audio_endpoint_rebuild_passed": True,
        "w05_desktop_restored_exact": True,
        "physical_confirmed": True,
        "no_signal_observed": False,
        "recovery_pending": False,
        "w05_trace": _make_w05_trace(),
    }


def _make_full_receipt() -> dict:
    return {
        "schema": 1,
        "kind": "yu-p5c-dual-topology-acceptance",
        "topologies": {
            topo: {
                "runs": {
                    desktop: _make_run(desktop)
                    for desktop in p5c.REQUIRED_INITIAL_DESKTOPS
                }
            }
            for topo in p5c.REQUIRED_TOPOLOGIES
        },
    }


class WindowsP5CAcceptanceTest(unittest.TestCase):
    def test_valid_dual_topology_dual_desktop_passes_but_not_full_release(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            gm = _make_trial_candidate(root)
            rec = _make_full_receipt()
            res = p5c.evaluate_p5c_acceptance(root, gm, rec)
            self.assertTrue(res["ok"])
            self.assertTrue(res["promote_to_p6"])
            self.assertFalse(res["full_release_qualified"])
            self.assertEqual(res["blockers"], [])

    def test_unsigned_candidate_blocked_by_trial_gate(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            gm = _make_trial_candidate(root)
            gm["signature_verified"] = False
            res = p5c.evaluate_p5c_acceptance(root, gm, _make_full_receipt())
            self.assertFalse(res["ok"])
            self.assertFalse(res["promote_to_p6"])
            self.assertIn("trial_gate_failed", res["blockers"][0])

    def test_missing_avr_topology_blocks_p6(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            gm = _make_trial_candidate(root)
            rec = _make_full_receipt()
            del rec["topologies"]["avr_jbl_avr1000"]
            res = p5c.evaluate_p5c_acceptance(root, gm, rec)
            self.assertFalse(res["ok"])
            self.assertFalse(res["promote_to_p6"])
            self.assertTrue(any("avr_jbl_avr1000" in b for b in res["blockers"]))

    def test_missing_hdr10_initial_desktop_blocks_p6(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            gm = _make_trial_candidate(root)
            rec = _make_full_receipt()
            del rec["topologies"]["direct_sony_a80k"]["runs"]["hdr10_ycbcr422_limited_12b"]
            res = p5c.evaluate_p5c_acceptance(root, gm, rec)
            self.assertFalse(res["ok"])
            self.assertTrue(any("hdr10_ycbcr422_limited_12b" in b for b in res["blockers"]))

    def test_audio_deadline_error_or_relaxed_3000ms_tolerance_blocks_p6(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            gm = _make_trial_candidate(root)
            rec = _make_full_receipt()
            run = rec["topologies"]["direct_sony_a80k"]["runs"]["sdr_rgb_full_8b"]
            run["audio_deadline_errors"] = 1
            run["audio_deadline_budget_ms"] = 3000.0
            run["tolerance_relaxed"] = True
            res = p5c.evaluate_p5c_acceptance(root, gm, rec)
            self.assertFalse(res["ok"])
            self.assertTrue(any("audio_deadline_errors" in b for b in res["blockers"]))
            self.assertTrue(any("tolerance_relaxed" in b for b in res["blockers"]))
            self.assertTrue(any("audio_deadline_budget_ms" in b for b in res["blockers"]))

    def test_no_signal_or_recovery_pending_or_failed_w05_step_blocks_p6(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            gm = _make_trial_candidate(root)
            rec = _make_full_receipt()
            run = rec["topologies"]["avr_jbl_avr1000"]["runs"]["hdr10_ycbcr422_limited_12b"]
            run["no_signal_observed"] = True
            run["recovery_pending"] = True
            run["w05_desktop_restored_exact"] = False
            run["w05_trace"] = _make_w05_trace(verdict="pending", fail_step="readback_2")
            res = p5c.evaluate_p5c_acceptance(root, gm, rec)
            self.assertFalse(res["ok"])
            self.assertTrue(any("no_signal_observed" in b for b in res["blockers"]))
            self.assertTrue(any("recovery_pending" in b for b in res["blockers"]))
            self.assertTrue(any("readback_2" in b for b in res["blockers"]))

    def test_unconfirmed_physical_or_incomplete_reopen_blocks_p6(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            gm = _make_trial_candidate(root)
            rec = _make_full_receipt()
            run = rec["topologies"]["direct_sony_a80k"]["runs"]["sdr_rgb_full_8b"]
            run["physical_confirmed"] = False
            run["reopen_passed"] = False
            run["audio_endpoint_rebuild_passed"] = False
            run["eof_reached"] = False
            res = p5c.evaluate_p5c_acceptance(root, gm, rec)
            self.assertFalse(res["ok"])
            self.assertFalse(res["promote_to_p6"])
            self.assertGreaterEqual(len(res["blockers"]), 4)


if __name__ == "__main__":
    unittest.main()
