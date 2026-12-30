"""Unit tests for independent P7 final-candidate release audit validator."""
from __future__ import annotations

import hashlib
import json
from pathlib import Path
import tempfile
import unittest
import zipfile

import windows_p7_release_audit as p7
from windows_release import EVIDENCE
from windows_sdk_contract import REPOSITORIES, digest, inventory


def _write_valid_jar(path: Path, payload_name: str) -> str:
    path.parent.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(path, "w") as zf:
        zf.writestr(payload_name, b"fixture-class-bytes")
    return digest(path)


def _write_licenses(root: Path) -> None:
    lic_dir = root / "licenses"
    lic_dir.mkdir(parents=True, exist_ok=True)
    for name in (
        "mpv-GPL",
        "mpv-LGPL",
        "CivetWeb",
        "libmadvr-LGPL",
        "libplacebo-LGPL",
        "FFmpeg-GPLv3",
        "CB1",
        "libbluray",
        "libudfread",
        "OpenJDK-JRE",
        "hdr210-gpu",
    ):
        (lic_dir / name).write_text(f"license notice for {name}\n", encoding="utf-8")


def _make_full_p7_fixture(root: Path) -> dict:
    sources = {repo: f"{idx:040x}" for idx, repo in enumerate(sorted(REPOSITORIES), start=1)}
    cand = root / "candidate"
    bundle = root / "bundle"
    sdk = root / "sdk"
    evidence = root / "evidence"
    for d in (cand, bundle, sdk, evidence):
        d.mkdir(parents=True, exist_ok=True)

    worker = cand / "mpv.exe"
    guardian = cand / "yu-display-guardian.exe"
    worker.write_bytes(b"final-p7-worker-fixture")
    guardian.write_bytes(b"final-p7-guardian-fixture")

    jvm_dll = cand / "runtime/java/bin/server/jvm.dll"
    jvm_dll.parent.mkdir(parents=True, exist_ok=True)
    jvm_dll.write_bytes(b"bundled-jvm-x64-fixture")

    j2se_sha = _write_valid_jar(cand / "runtime/bluray/libbluray-j2se-1.5.2.jar", "org/videolan/Main.class")
    awt_sha = _write_valid_jar(cand / "runtime/bluray/libbluray-awt-j2se-1.5.2.jar", "org/videolan/Awt.class")

    _write_licenses(cand)
    _write_licenses(sdk)

    wm = {
        "schema": 1,
        "kind": "yu-player-worker-manifest",
        "platform": "windows-x64",
        "profile": "full",
        "qa_only": False,
        "sources": sources,
        "bluray_runtime": {
            "libbluray_version": "1.5.2",
            "java_home": "runtime/java",
            "java_source": "temurin-bundled",
            "java_version": "17.0.12",
            "java_arch": "x64",
            "license_notice": "licenses/OpenJDK-JRE",
            "java_files": {
                "runtime/java/bin/server/jvm.dll": digest(jvm_dll),
            },
            "bluray_jars": {
                "runtime/bluray/libbluray-j2se-1.5.2.jar": j2se_sha,
                "runtime/bluray/libbluray-awt-j2se-1.5.2.jar": awt_sha,
            },
        },
    }
    wm_path = cand / "worker-manifest.json"
    wm_path.write_text(json.dumps(wm, indent=2), encoding="utf-8")

    signer = "CN=YU Player Final Release"
    worker_sha = digest(worker)
    guardian_sha = digest(guardian)
    manifest_sha = digest(wm_path)
    cand_sha = p7._compute_candidate_sha256(sources, worker_sha, guardian_sha, manifest_sha, signer)

    cand_manifest = {
        "schema": 1,
        "kind": p7.P7_CANDIDATE_KIND,
        "platform": "windows-x64",
        "profile": "full",
        "build_profile": "full",
        "publishable": True,
        "qa_only": False,
        "qa_marker_present": False,
        "source_tree_clean": True,
        "signature_verified": True,
        "signer_identity": signer,
        "sources": sources,
        "worker_sha256": worker_sha,
        "guardian_sha256": guardian_sha,
        "manifest_sha256": manifest_sha,
        "candidate_sha256": cand_sha,
    }

    # Build bundle, sdk, release receipt and 7 independent evidence files.
    (bundle / "YUPlayer.exe").write_bytes(b"yuplayer-final-bundle-fixture")
    (sdk / "bin").mkdir(parents=True, exist_ok=True)
    (sdk / "bin/libmpv-2.dll").write_bytes(b"libmpv-final-fixture")
    sdk_meta = {"files": inventory(sdk), "platform": "windows-x64", "profile": "full", "publishable": True}
    (sdk / "manifest.json").write_text(json.dumps(sdk_meta), encoding="utf-8")
    sdk_manifest_sha = digest(sdk / "manifest.json")
    bundle_files = inventory(bundle)

    release_receipt = {
        "schema": 1,
        "kind": "yu-windows-full-release-qualification",
        "platform": "windows-x64",
        "profile": "full",
        "state": "passed",
        "publishable": True,
        "sources": sources,
        "bundle_files": bundle_files,
        "sdk_files": inventory(sdk),
        "sdk_manifest_sha256": sdk_manifest_sha,
        "candidate_sha256": cand_sha,
        "evidence": {},
    }
    for case in sorted(EVIDENCE):
        ev_path = evidence / f"{case}.json"
        ev_path.write_text(json.dumps({
            "schema": 1,
            "state": "passed",
            "test": case,
            "sources": sources,
            "sdk_manifest_sha256": sdk_manifest_sha,
            "bundle_files": bundle_files,
            "candidate_sha256": cand_sha,
        }), encoding="utf-8")
        release_receipt["evidence"][case] = {"status": "passed", "sha256": digest(ev_path)}

    rel_receipt_path = root / "release-receipt.json"
    rel_receipt_path.write_text(json.dumps(release_receipt), encoding="utf-8")
    rel_receipt_sha = digest(rel_receipt_path)

    # Dual-topology 6-stage x 2-source-kind x 2-initial-desktop matrix receipt.
    topologies = {}
    for topo_idx, topo in enumerate(p7.REQUIRED_TOPOLOGIES, start=1):
        entries = []
        for stage in p7.REQUIRED_STAGES:
            for src_kind in p7.REQUIRED_SOURCE_KINDS:
                for desktop in p7.REQUIRED_INITIAL_DESKTOPS:
                    tag = f"{topo}/{stage}/{src_kind}/{desktop}".encode("utf-8")
                    rsha = hashlib.sha256(tag).hexdigest()
                    entry = {
                        "topology": topo,
                        "stage": stage,
                        "source_kind": src_kind,
                        "initial_desktop": desktop,
                        "status": "passed",
                        "candidate_sha256": cand_sha,
                        "receipt_sha256": rsha,
                        "physical_confirmed": True,
                        "no_signal_observed": False,
                        "recovery_pending": False,
                    }
                    if stage == "full_feature":
                        entry.update({
                            "total_frames": 10000,
                            "audio_deadline_errors": 0,
                            "tolerance_relaxed": False,
                            "audio_deadline_budget_ms": 120.0,
                            "eof_reached": True,
                            "w05_desktop_restored_exact": True,
                        })
                    elif stage == "reopen":
                        entry["reopen_passed"] = True
                    elif stage == "controlled_fault":
                        entry["recovery_verified"] = True
                    entries.append(entry)
        topologies[topo] = {
            "topology_endpoint_id": f"hdmi-ep-{topo_idx}-{topo}",
            "audio_evidence": {
                mode: {
                    "status": "passed",
                    "receiver_confirmed": True,
                    "candidate_sha256": cand_sha,
                }
                for mode in p7.REQUIRED_AUDIO_MODES
            },
            "entries": entries,
        }

    matrix = {
        "schema": 1,
        "kind": p7.P7_MATRIX_KIND,
        "candidate_sha256": cand_sha,
        "sources": sources,
        "topologies": topologies,
    }

    r15 = {
        "schema": 1,
        "kind": p7.P7_R15_KIND,
        "candidate_sha256": cand_sha,
        "domains": {dom: {"status": "passed"} for dom in p7.REQUIRED_R15_DOMAINS},
        "video_params_count": 34,
        "legacy_settings_preserved": True,
        "legacy_route_rollback_verified": True,
        "recovery_pending_preserved": True,
        "recovery_journal_preserved": True,
    }

    review = {
        "schema": 1,
        "kind": p7.P7_REVIEW_KIND,
        "open_p0_blockers": 0,
        "open_p0_ids": [],
    }

    return {
        "candidate_dir": cand,
        "candidate_manifest": cand_manifest,
        "matrix_receipt": matrix,
        "bundle_dir": bundle,
        "sdk_dir": sdk,
        "release_receipt_path": rel_receipt_path,
        "release_receipt_sha256": rel_receipt_sha,
        "evidence_root": evidence,
        "r15_manifest": r15,
        "review_status": review,
        "env": {},
        "check_pe": False,
    }


class WindowsP7ReleaseAuditTest(unittest.TestCase):
    def test_valid_synthetic_final_candidate_qualifies(self):
        with tempfile.TemporaryDirectory() as td:
            fx = _make_full_p7_fixture(Path(td).resolve())
            res = p7.evaluate_p7_release_audit(**fx)
            self.assertTrue(res["qualified"], msg=res["blocked_reasons"])
            self.assertEqual(res["status"], "qualified")
            self.assertTrue(res["p7_00_ok"])
            self.assertTrue(res["p7_01_ok"])
            self.assertTrue(res["p7_02_ok"])
            self.assertFalse(res["early_trial_receipt_rejected"])
            self.assertEqual(res["open_p0_blockers"], 0)
            self.assertEqual(res["coverage"]["passed_cells"], 48)
            self.assertEqual(res["blocked_reasons"], [])

    def test_rejects_qa_marker_on_disk_and_env_var(self):
        with tempfile.TemporaryDirectory() as td:
            fx = _make_full_p7_fixture(Path(td).resolve())
            marker = fx["candidate_dir"] / p7.QA_MARKER_REL
            marker.parent.mkdir(parents=True, exist_ok=True)
            marker.write_text("{}", encoding="utf-8")
            fx["env"] = {"YU_P1_SIGNED_TRIAL_BUILD": "1"}
            res = p7.evaluate_p7_release_audit(**fx)
            self.assertFalse(res["qualified"])
            self.assertFalse(res["p7_00_ok"])
            self.assertTrue(any("native-qa-sdk.json" in r for r in res["blocked_reasons"]))
            self.assertTrue(any("YU_P1_SIGNED_TRIAL_BUILD" in r for r in res["blocked_reasons"]))

    def test_rejects_p5_trial_receipt_masquerading_as_p7_final(self):
        with tempfile.TemporaryDirectory() as td:
            fx = _make_full_p7_fixture(Path(td).resolve())
            fx["matrix_receipt"]["kind"] = "yu-p5c-dual-topology-acceptance"
            fx["matrix_receipt"]["phase"] = "p5c"
            res = p7.evaluate_p7_release_audit(**fx)
            self.assertFalse(res["qualified"])
            self.assertTrue(res["early_trial_receipt_rejected"])
            self.assertTrue(any("early_trial_receipt_rejected" in r for r in res["blocked_reasons"]))

    def test_rejects_missing_worker_guardian_jar_and_jre(self):
        with tempfile.TemporaryDirectory() as td:
            fx = _make_full_p7_fixture(Path(td).resolve())
            (fx["candidate_dir"] / "mpv.exe").unlink()
            (fx["candidate_dir"] / "yu-display-guardian.exe").unlink()
            (fx["candidate_dir"] / "runtime/bluray/libbluray-awt-j2se-1.5.2.jar").unlink()
            (fx["candidate_dir"] / "runtime/java/bin/server/jvm.dll").unlink()
            res = p7.evaluate_p7_release_audit(**fx)
            self.assertFalse(res["qualified"])
            self.assertFalse(res["p7_00_ok"])
            self.assertTrue(any("mpv.exe" in r for r in res["blocked_reasons"]))
            self.assertTrue(any("yu-display-guardian.exe" in r for r in res["blocked_reasons"]))
            self.assertTrue(any("bluray_jars" in r for r in res["blocked_reasons"]))
            self.assertTrue(any("bundled JRE" in r for r in res["blocked_reasons"]))

    def test_rejects_missing_avr_topology_and_cross_topology_substitution(self):
        with tempfile.TemporaryDirectory() as td:
            fx = _make_full_p7_fixture(Path(td).resolve())
            del fx["matrix_receipt"]["topologies"]["avr_jbl_avr1000"]
            res = p7.evaluate_p7_release_audit(**fx)
            self.assertFalse(res["qualified"])
            self.assertFalse(res["p7_01_ok"])
            self.assertTrue(any("avr_jbl_avr1000" in r for r in res["blocked_reasons"]))

        with tempfile.TemporaryDirectory() as td:
            fx = _make_full_p7_fixture(Path(td).resolve())
            direct = fx["matrix_receipt"]["topologies"]["direct_sony_a80k"]
            avr = fx["matrix_receipt"]["topologies"]["avr_jbl_avr1000"]
            avr["topology_endpoint_id"] = direct["topology_endpoint_id"]
            avr["entries"][0]["receipt_sha256"] = direct["entries"][0]["receipt_sha256"]
            res = p7.evaluate_p7_release_audit(**fx)
            self.assertFalse(res["qualified"])
            self.assertTrue(any("cannot substitute" in r for r in res["blocked_reasons"]))
            self.assertTrue(any("substitution forbidden" in r for r in res["blocked_reasons"]))

    def test_rejects_missing_hdr10_desktop_and_missing_passthrough_audio(self):
        with tempfile.TemporaryDirectory() as td:
            fx = _make_full_p7_fixture(Path(td).resolve())
            entries = fx["matrix_receipt"]["topologies"]["direct_sony_a80k"]["entries"]
            fx["matrix_receipt"]["topologies"]["direct_sony_a80k"]["entries"] = [
                e for e in entries if e["initial_desktop"] != "hdr10_ycbcr422_limited_12b"
            ]
            del fx["matrix_receipt"]["topologies"]["avr_jbl_avr1000"]["audio_evidence"]["passthrough"]
            res = p7.evaluate_p7_release_audit(**fx)
            self.assertFalse(res["qualified"])
            self.assertTrue(any("hdr10_ycbcr422_limited_12b" in r for r in res["blocked_reasons"]))
            self.assertTrue(any("passthrough" in r for r in res["blocked_reasons"]))

    def test_rejects_missing_license_notice(self):
        with tempfile.TemporaryDirectory() as td:
            fx = _make_full_p7_fixture(Path(td).resolve())
            (fx["candidate_dir"] / "licenses/OpenJDK-JRE").unlink()
            (fx["candidate_dir"] / "licenses/hdr210-gpu").unlink()
            res = p7.evaluate_p7_release_audit(**fx)
            self.assertFalse(res["qualified"])
            self.assertFalse(res["p7_02_ok"])
            self.assertTrue(any("jre" in r for r in res["blocked_reasons"]))
            self.assertTrue(any("hdr210-gpu" in r for r in res["blocked_reasons"]))

    def test_rejects_tampered_evidence_and_dirty_tree(self):
        with tempfile.TemporaryDirectory() as td:
            fx = _make_full_p7_fixture(Path(td).resolve())
            fx["candidate_manifest"]["source_tree_clean"] = False
            ev = fx["evidence_root"] / "cold_start_clean_pc.json"
            ev.write_text('{"tampered": true}', encoding="utf-8")
            res = p7.evaluate_p7_release_audit(**fx)
            self.assertFalse(res["qualified"])
            self.assertTrue(any("dirty tree" in r for r in res["blocked_reasons"]))
            self.assertTrue(any("Evidence altered" in r for r in res["blocked_reasons"]))

    def test_blocks_when_open_p0_blockers_greater_than_zero(self):
        with tempfile.TemporaryDirectory() as td:
            fx = _make_full_p7_fixture(Path(td).resolve())
            fx["review_status"] = {
                "schema": 1,
                "kind": p7.P7_REVIEW_KIND,
                "open_p0_blockers": 12,
                "open_p0_ids": [
                    "REV-001", "REV-002", "REV-003", "REV-004",
                    "REV-005", "REV-006", "REV-007", "REV-008",
                    "REV-011", "REV-028", "REV-044", "REV-048",
                ],
            }
            res = p7.evaluate_p7_release_audit(**fx)
            self.assertFalse(res["qualified"])
            self.assertEqual(res["status"], "blocked")
            self.assertTrue(res["p7_00_ok"])
            self.assertTrue(res["p7_01_ok"])
            self.assertFalse(res["p7_02_ok"])
            self.assertEqual(res["open_p0_blockers"], 12)
            self.assertTrue(any("open_p0_blockers=12" in r for r in res["blocked_reasons"]))
            self.assertTrue(any("REV-048" in r for r in res["blocked_reasons"]))

    def test_rejects_r15_rollback_failure_and_relaxed_tolerance(self):
        with tempfile.TemporaryDirectory() as td:
            fx = _make_full_p7_fixture(Path(td).resolve())
            fx["r15_manifest"]["recovery_journal_preserved"] = False
            fx["r15_manifest"]["video_params_count"] = 33
            for e in fx["matrix_receipt"]["topologies"]["direct_sony_a80k"]["entries"]:
                if e["stage"] == "full_feature":
                    e["tolerance_relaxed"] = True
                    e["audio_deadline_errors"] = 1
                    break
            res = p7.evaluate_p7_release_audit(**fx)
            self.assertFalse(res["qualified"])
            self.assertTrue(any("recovery_journal_preserved" in r for r in res["blocked_reasons"]))
            self.assertTrue(any("video_params_count" in r for r in res["blocked_reasons"]))
            self.assertTrue(any("tolerance_relaxed" in r for r in res["blocked_reasons"]))
            self.assertTrue(any("audio_deadline_errors" in r for r in res["blocked_reasons"]))


if __name__ == "__main__":
    unittest.main()
