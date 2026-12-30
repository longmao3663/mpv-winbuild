"""Independent P7 final-candidate release audit validator (P7-00 / P7-01 / P7-02).

Strictly separates early P5/P6 trial builds from a final P7 FULL release
candidate and enforces:
- P7-00: Exact 8-repository commit freeze, clean tree, Worker + Guardian +
         libbluray 1.5.2 paired JARs + bundled x64 JRE, zero QA markers,
         verified signature metadata, and rejection of early trial receipts.
- P7-01: Dual-topology (direct_sony_a80k & avr_jbl_avr1000, non-substitutable)
         6-stage x 2-source-kind x 2-initial-desktop hardware evidence matrix
         plus per-topology passthrough/PCM audio evidence bound to one candidate.
- P7-02: License boundary notices, windows_release.py 7 independent evidence
         receipts bound to the same release, R15 equivalence & upgrade/rollback
         retention, and open_p0_blockers == 0 gate.

This validator never mints signatures, never strips QA markers, never bypasses
windows_tasks.py or windows_release.py, and never calls any display API.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import sys
from typing import Mapping

import windows_bluray as bluray
import windows_release as release_gate
from windows_sdk_contract import REPOSITORIES, clean_entry, digest, pe_x64, require

P7_AUDIT_SCHEMA = 1
P7_CANDIDATE_KIND = "yu-p7-final-candidate"
P7_MATRIX_KIND = "yu-p7-dual-topology-matrix"
P7_R15_KIND = "yu-p7-r15-equivalence"
P7_REVIEW_KIND = "yu-p7-review-status"
P7_RESULT_KIND = "yu-p7-release-audit-result"

_HEX40 = re.compile(r"^[a-f0-9]{40}$")
_HEX64 = re.compile(r"^[a-f0-9]{64}$")

EARLY_TRIAL_KINDS = frozenset({
    "yu-controlled-signed-trial-gate",
    "yu-p5c-dual-topology-acceptance",
    "yu-p6-trial-receipt",
    "yu-p6ab-trial-receipt",
    "yu-windows-native-sdk",
})
EARLY_TRIAL_PHASES = frozenset({
    "p5", "p5a", "p5b", "p5c", "p6", "p6a", "p6b", "trial",
})
FORBIDDEN_QA_ENV_VARS = (
    "YU_P1_SIGNED_TRIAL_BUILD",
    "FLYNARWHAL_NATIVE_QA_SDK",
    "FLYNARWHAL_NATIVE_QA_MANIFEST_SHA256",
    "FLYNARWHAL_V8_COMPILE_ONLY_LOCK",
    "YU_TASK_CONTRACT",
)
QA_MARKER_REL = "data/windows-dv/native-qa-sdk.json"
WORKER_REL = "mpv.exe"
GUARDIAN_REL = "yu-display-guardian.exe"
WORKER_MANIFEST_REL = "worker-manifest.json"

REQUIRED_TOPOLOGIES = ("direct_sony_a80k", "avr_jbl_avr1000")
REQUIRED_STAGES = (
    "original_picture",
    "pure_video",
    "overlay_short",
    "full_feature",
    "reopen",
    "controlled_fault",
)
REQUIRED_SOURCE_KINDS = ("local_file", "bdmv_disc")
REQUIRED_INITIAL_DESKTOPS = ("sdr_rgb_full_8b", "hdr10_ycbcr422_limited_12b")
REQUIRED_AUDIO_MODES = ("passthrough", "pcm")

W04_CHECKPOINT_FRAME = 8660
MAX_STRICT_AUDIO_DEADLINE_BUDGET_MS = 250.0

# Accepted filename stems/exact names under licenses/ for each required component.
REQUIRED_LICENSE_COMPONENTS: dict[str, tuple[str, ...]] = {
    "mpv": ("mpv-GPL", "mpv-LGPL", "mpv"),
    "ffmpeg": ("FFmpeg-GPLv3", "ffmpeg", "FFmpeg"),
    "libplacebo": ("libplacebo-LGPL", "libplacebo"),
    "libbluray": ("libbluray",),
    "libudfread": ("libudfread",),
    "jre": ("OpenJDK-JRE", "openjdk", "jre", "JRE"),
    "cb1": ("CB1", "cb1"),
    "hdr210-gpu": ("hdr210-gpu", "HDR210-GPU", "hdr210"),
    "civetweb": ("CivetWeb", "civetweb"),
}

REQUIRED_R15_DOMAINS = (
    "local_file",
    "bluray_disc",
    "video_params",
    "display_audio",
    "legacy_platforms",
)


def _is_strict_int(value: object) -> bool:
    return isinstance(value, int) and not isinstance(value, bool)


def _is_hex64(value: object) -> bool:
    return isinstance(value, str) and bool(_HEX64.match(value))


def _is_hex40(value: object) -> bool:
    return isinstance(value, str) and bool(_HEX40.match(value))


def _looks_like_early_trial(obj: object) -> str | None:
    if not isinstance(obj, dict):
        return None
    kind = obj.get("kind")
    if isinstance(kind, str) and kind in EARLY_TRIAL_KINDS:
        return f"early_trial_receipt_rejected: forbidden kind={kind}"
    if obj.get("build_profile") == "controlled_trial":
        return "early_trial_receipt_rejected: build_profile=controlled_trial"
    if obj.get("is_early_trial") is True:
        return "early_trial_receipt_rejected: is_early_trial=true"
    phase = obj.get("phase")
    if isinstance(phase, str) and phase.casefold() in EARLY_TRIAL_PHASES:
        return f"early_trial_receipt_rejected: phase={phase}"
    return None


def _compute_candidate_sha256(
    sources: Mapping[str, str],
    worker_sha: str,
    guardian_sha: str,
    manifest_sha: str,
    signer_identity: str,
) -> str:
    payload = {
        "schema": P7_AUDIT_SCHEMA,
        "kind": P7_CANDIDATE_KIND,
        "sources": {k: sources[k] for k in sorted(sources)},
        "worker_sha256": worker_sha,
        "guardian_sha256": guardian_sha,
        "manifest_sha256": manifest_sha,
        "signer_identity": signer_identity,
    }
    encoded = json.dumps(payload, sort_keys=True, separators=(",", ":")).encode("utf-8")
    return hashlib.sha256(encoded).hexdigest()


def _validate_sources_map(sources: object, label: str, reasons: list[str]) -> dict[str, str] | None:
    if not isinstance(sources, dict):
        reasons.append(f"{label}: sources must be an object with exact 8 repositories")
        return None
    if set(sources.keys()) != REPOSITORIES:
        missing = sorted(REPOSITORIES - set(sources.keys()))
        extra = sorted(set(sources.keys()) - REPOSITORIES)
        reasons.append(f"{label}: sources mismatch (missing={missing}, extra={extra})")
        return None
    for repo in sorted(REPOSITORIES):
        if not _is_hex40(sources[repo]):
            reasons.append(f"{label}: invalid 40-hex commit SHA for {repo}")
            return None
    return {k: sources[k] for k in sorted(REPOSITORIES)}


def audit_p7_00_candidate(
    candidate_dir: Path,
    candidate_manifest: dict,
    *,
    env: Mapping[str, str] | None = None,
    check_pe: bool = True,
) -> tuple[bool, str | None, list[str], bool, dict | None]:
    """Audit P7-00 final candidate identity, artifacts, bluray runtime, and zero QA flags.

    Returns (ok, candidate_sha256, blocked_reasons, early_trial_rejected, clean_sources).
    """
    reasons: list[str] = []
    early_rejected = False

    if not isinstance(candidate_manifest, dict):
        return False, None, ["p7_00: candidate_manifest must be a JSON object"], False, None

    early_hit = _looks_like_early_trial(candidate_manifest)
    if early_hit is not None:
        reasons.append(early_hit)
        early_rejected = True

    if candidate_manifest.get("schema") != P7_AUDIT_SCHEMA:
        reasons.append("p7_00: unsupported candidate_manifest schema")
    if candidate_manifest.get("kind") != P7_CANDIDATE_KIND:
        reasons.append(f"p7_00: invalid candidate_manifest kind ({candidate_manifest.get('kind')!r})")
    if candidate_manifest.get("platform") != "windows-x64":
        reasons.append("p7_00: platform must be windows-x64")

    profile = candidate_manifest.get("profile")
    build_profile = candidate_manifest.get("build_profile")
    if profile != "full" or build_profile != "full":
        reasons.append(
            f"p7_00: profile/build_profile must both be 'full' (got {profile!r}/{build_profile!r})"
        )
    if candidate_manifest.get("publishable") is not True:
        reasons.append("p7_00: publishable must be true for final candidate")
    if candidate_manifest.get("qa_only") is True:
        reasons.append("p7_00: qa_only build cannot pass final candidate audit")
    if candidate_manifest.get("qa_marker_present") is True:
        reasons.append("p7_00: qa_marker_present must be false")
    if candidate_manifest.get("source_tree_clean") is not True:
        reasons.append("p7_00: source_tree_clean must be true (dirty tree rejected)")

    active_env = os.environ if env is None else env
    for var in FORBIDDEN_QA_ENV_VARS:
        if active_env.get(var):
            reasons.append(f"p7_00: forbidden QA/experimental env var active: {var}")

    root = Path(candidate_dir).absolute()
    if not root.is_dir():
        return False, None, reasons + [f"p7_00: candidate_dir missing: {root}"], early_rejected, None
    try:
        clean_entry(root)
    except ValueError as exc:
        return False, None, reasons + [f"p7_00: {exc}"], early_rejected, None

    if (root / QA_MARKER_REL).exists() or (root / QA_MARKER_REL).is_symlink():
        reasons.append(f"p7_00: forbidden QA marker present on disk: {QA_MARKER_REL}")

    sources = _validate_sources_map(candidate_manifest.get("sources"), "p7_00", reasons)

    if candidate_manifest.get("signature_verified") is not True:
        reasons.append("p7_00: signature_verified must be true")
    signer = candidate_manifest.get("signer_identity")
    signer_clean = signer.strip() if isinstance(signer, str) else ""
    if not signer_clean:
        reasons.append("p7_00: missing signer_identity")

    artifact_shas: dict[str, str] = {}
    for key, rel in (
        ("worker_sha256", WORKER_REL),
        ("guardian_sha256", GUARDIAN_REL),
        ("manifest_sha256", WORKER_MANIFEST_REL),
    ):
        expected = candidate_manifest.get(key)
        target = root / rel
        if not target.is_file() or target.is_symlink() or target.stat().st_size == 0:
            reasons.append(f"p7_00: missing or invalid artifact: {rel}")
            continue
        try:
            clean_entry(target)
            if check_pe and rel.endswith(".exe"):
                pe_x64(target)
            actual = digest(target)
        except (OSError, ValueError) as exc:
            reasons.append(f"p7_00: artifact check failed for {rel}: {exc}")
            continue
        if not _is_hex64(expected):
            reasons.append(f"p7_00: invalid expected {key}")
        elif actual != expected:
            reasons.append(f"p7_00: {key} mismatch for {rel}")
        artifact_shas[key] = actual

    # Validate worker-manifest.json contents and bluray_runtime (1.5.2 dual JAR + bundled JRE).
    wm_path = root / WORKER_MANIFEST_REL
    if wm_path.is_file() and not wm_path.is_symlink():
        try:
            wm = json.loads(wm_path.read_text(encoding="utf-8"))
        except (OSError, ValueError) as exc:
            reasons.append(f"p7_00: unreadable {WORKER_MANIFEST_REL}: {exc}")
            wm = None
        if isinstance(wm, dict):
            if wm.get("profile") != "full" or wm.get("qa_only") is True:
                reasons.append("p7_00: worker-manifest.json declares non-full or QA build")
            wm_sources = wm.get("sources")
            if sources is not None and wm_sources != sources:
                reasons.append("p7_00: worker-manifest.json sources do not match candidate_manifest")
            br_rt = wm.get("bluray_runtime")
            if not isinstance(br_rt, dict):
                reasons.append("p7_00: missing bluray_runtime in worker-manifest.json")
            else:
                if br_rt.get("libbluray_version") != bluray.LIBBLURAY_VERSION:
                    reasons.append(
                        f"p7_00: bluray_runtime.libbluray_version must be {bluray.LIBBLURAY_VERSION}"
                    )
                if br_rt.get("java_home") != "runtime/java" or br_rt.get("java_arch") != "x64":
                    reasons.append("p7_00: bluray_runtime must declare x64 bundled runtime/java")
                jar_res = bluray.validate_bdj_jars(
                    root / "runtime/bluray", version=bluray.LIBBLURAY_VERSION
                )
                if not jar_res["ok"]:
                    reasons.append(f"p7_00: bluray_jars invalid: {jar_res['diagnostic']}")
                else:
                    declared_jars = br_rt.get("bluray_jars")
                    if not isinstance(declared_jars, dict):
                        reasons.append("p7_00: bluray_runtime.bluray_jars must be an object")
                    else:
                        for jar_name, actual_sha in jar_res["jars"].items():
                            rel_jar = f"runtime/bluray/{jar_name}"
                            if declared_jars.get(rel_jar) != actual_sha:
                                reasons.append(f"p7_00: bluray_jars SHA256 mismatch for {rel_jar}")
                java_res = bluray.validate_java_runtime(root / "runtime/java", expected_arch="x64")
                if not java_res["ok"]:
                    reasons.append(f"p7_00: bundled JRE invalid: {java_res['diagnostic']}")
                else:
                    declared_java = br_rt.get("java_files")
                    if not isinstance(declared_java, dict):
                        reasons.append("p7_00: bluray_runtime.java_files must be an object")
                    else:
                        jvm_rel = f"runtime/java/{bluray.JAVA_JVM_REL}"
                        if declared_java.get(jvm_rel) != java_res["java_files"][bluray.JAVA_JVM_REL]:
                            reasons.append(f"p7_00: bundled JRE SHA256 mismatch for {jvm_rel}")
        elif wm is not None:
            reasons.append("p7_00: worker-manifest.json must be a JSON object")

    candidate_sha: str | None = None
    if sources is not None and signer_clean and len(artifact_shas) == 3:
        candidate_sha = _compute_candidate_sha256(
            sources,
            artifact_shas["worker_sha256"],
            artifact_shas["guardian_sha256"],
            artifact_shas["manifest_sha256"],
            signer_clean,
        )
        declared_cand_sha = candidate_manifest.get("candidate_sha256")
        if declared_cand_sha is not None and declared_cand_sha != candidate_sha:
            reasons.append("p7_00: candidate_sha256 does not match computed candidate identity")

    return len(reasons) == 0, candidate_sha, reasons, early_rejected, sources


def audit_p7_01_matrix(
    matrix_receipt: dict,
    *,
    expected_candidate_sha256: str | None,
    expected_sources: Mapping[str, str] | None,
) -> tuple[bool, list[str], bool, dict]:
    """Audit P7-01 dual-topology 6-stage real-hardware evidence matrix."""
    reasons: list[str] = []
    early_rejected = False
    coverage = {
        "required_cells": len(REQUIRED_TOPOLOGIES)
        * len(REQUIRED_STAGES)
        * len(REQUIRED_SOURCE_KINDS)
        * len(REQUIRED_INITIAL_DESKTOPS),
        "passed_cells": 0,
        "topologies": {},
    }

    if not isinstance(matrix_receipt, dict):
        return False, ["p7_01: matrix_receipt must be a JSON object"], False, coverage

    early_hit = _looks_like_early_trial(matrix_receipt)
    if early_hit is not None:
        reasons.append(early_hit)
        early_rejected = True

    if matrix_receipt.get("schema") != P7_AUDIT_SCHEMA:
        reasons.append("p7_01: unsupported matrix_receipt schema")
    if matrix_receipt.get("kind") != P7_MATRIX_KIND:
        reasons.append(f"p7_01: invalid matrix_receipt kind ({matrix_receipt.get('kind')!r})")

    rec_cand_sha = matrix_receipt.get("candidate_sha256")
    if expected_candidate_sha256 is not None:
        if rec_cand_sha != expected_candidate_sha256:
            reasons.append("p7_01: matrix_receipt candidate_sha256 does not match final candidate")
    elif not _is_hex64(rec_cand_sha):
        reasons.append("p7_01: missing or invalid matrix_receipt candidate_sha256")

    rec_sources = _validate_sources_map(matrix_receipt.get("sources"), "p7_01", reasons)
    if expected_sources is not None and rec_sources is not None and rec_sources != dict(expected_sources):
        reasons.append("p7_01: matrix_receipt sources do not match final candidate sources")

    topos = matrix_receipt.get("topologies")
    if not isinstance(topos, dict):
        reasons.append("p7_01: missing topologies map")
        return False, reasons, early_rejected, coverage

    seen_endpoint_ids: dict[str, str] = {}
    seen_receipt_shas: dict[str, str] = {}

    for topo in REQUIRED_TOPOLOGIES:
        topo_obj = topos.get(topo)
        if not isinstance(topo_obj, dict):
            reasons.append(f"p7_01: missing required topology: {topo}")
            continue

        ep_id = topo_obj.get("topology_endpoint_id")
        if not isinstance(ep_id, str) or not ep_id.strip():
            reasons.append(f"p7_01: {topo}: missing topology_endpoint_id")
        else:
            ep_norm = ep_id.strip()
            if ep_norm in seen_endpoint_ids:
                reasons.append(
                    f"p7_01: {topo}: topology_endpoint_id duplicates {seen_endpoint_ids[ep_norm]} "
                    "(direct and AVR cannot substitute)"
                )
            else:
                seen_endpoint_ids[ep_norm] = topo

        audio_ev = topo_obj.get("audio_evidence")
        if not isinstance(audio_ev, dict):
            reasons.append(f"p7_01: {topo}: missing audio_evidence map")
        else:
            for mode in REQUIRED_AUDIO_MODES:
                entry = audio_ev.get(mode)
                if not isinstance(entry, dict):
                    reasons.append(f"p7_01: {topo}: missing audio mode evidence: {mode}")
                    continue
                if entry.get("status") != "passed":
                    reasons.append(f"p7_01: {topo}: audio mode {mode} not passed")
                if entry.get("receiver_confirmed") is not True:
                    reasons.append(f"p7_01: {topo}: audio mode {mode} receiver_confirmed must be true")
                if expected_candidate_sha256 is not None and entry.get("candidate_sha256") != expected_candidate_sha256:
                    reasons.append(f"p7_01: {topo}: audio mode {mode} candidate_sha256 mismatch")

        entries = topo_obj.get("entries")
        if not isinstance(entries, list):
            reasons.append(f"p7_01: {topo}: missing entries list")
            continue

        cell_map: dict[tuple[str, str, str], dict] = {}
        for idx, entry in enumerate(entries):
            if not isinstance(entry, dict):
                reasons.append(f"p7_01: {topo}[{idx}]: entry must be an object")
                continue
            early_entry = _looks_like_early_trial(entry)
            if early_entry is not None:
                reasons.append(f"p7_01: {topo}[{idx}]: {early_entry}")
                early_rejected = True
            if entry.get("topology") != topo:
                reasons.append(
                    f"p7_01: {topo}[{idx}]: topology field mismatch ({entry.get('topology')!r})"
                )
                continue
            stage = entry.get("stage")
            src_kind = entry.get("source_kind")
            desktop = entry.get("initial_desktop")
            if stage in REQUIRED_STAGES and src_kind in REQUIRED_SOURCE_KINDS and desktop in REQUIRED_INITIAL_DESKTOPS:
                key = (stage, src_kind, desktop)
                if key in cell_map:
                    reasons.append(f"p7_01: {topo}: duplicate matrix entry for {stage}/{src_kind}/{desktop}")
                else:
                    cell_map[key] = entry

        topo_passed = 0
        for stage in REQUIRED_STAGES:
            for src_kind in REQUIRED_SOURCE_KINDS:
                for desktop in REQUIRED_INITIAL_DESKTOPS:
                    prefix = f"p7_01: {topo}/{stage}/{src_kind}/{desktop}"
                    entry = cell_map.get((stage, src_kind, desktop))
                    if entry is None:
                        reasons.append(f"{prefix}: missing required matrix cell")
                        continue
                    cell_errs = 0
                    if entry.get("status") != "passed":
                        reasons.append(f"{prefix}: status must be 'passed'")
                        cell_errs += 1
                    if expected_candidate_sha256 is not None and entry.get("candidate_sha256") != expected_candidate_sha256:
                        reasons.append(f"{prefix}: candidate_sha256 mismatch")
                        cell_errs += 1
                    rsha = entry.get("receipt_sha256")
                    if not _is_hex64(rsha):
                        reasons.append(f"{prefix}: invalid or missing receipt_sha256")
                        cell_errs += 1
                    else:
                        prev_owner = seen_receipt_shas.get(rsha)
                        if prev_owner is not None and prev_owner.split("/")[0] != topo:
                            reasons.append(
                                f"{prefix}: receipt_sha256 reused from {prev_owner} "
                                "(cross-topology substitution forbidden)"
                            )
                            cell_errs += 1
                        else:
                            seen_receipt_shas[rsha] = f"{topo}/{stage}/{src_kind}/{desktop}"
                    if entry.get("physical_confirmed") is not True:
                        reasons.append(f"{prefix}: physical_confirmed must be true")
                        cell_errs += 1
                    if entry.get("no_signal_observed") is not False:
                        reasons.append(f"{prefix}: no_signal_observed must be false")
                        cell_errs += 1
                    if entry.get("recovery_pending") is not False:
                        reasons.append(f"{prefix}: recovery_pending must be false")
                        cell_errs += 1

                    if stage == "full_feature":
                        tf = entry.get("total_frames")
                        if not _is_strict_int(tf) or tf <= W04_CHECKPOINT_FRAME:
                            reasons.append(f"{prefix}: total_frames must be > {W04_CHECKPOINT_FRAME}")
                            cell_errs += 1
                        dl_errs = entry.get("audio_deadline_errors")
                        if not _is_strict_int(dl_errs) or dl_errs != 0:
                            reasons.append(f"{prefix}: audio_deadline_errors must be 0")
                            cell_errs += 1
                        if entry.get("tolerance_relaxed") is not False:
                            reasons.append(f"{prefix}: tolerance_relaxed must be false")
                            cell_errs += 1
                        budget = entry.get("audio_deadline_budget_ms", 120.0)
                        if (
                            not isinstance(budget, (int, float))
                            or isinstance(budget, bool)
                            or budget > MAX_STRICT_AUDIO_DEADLINE_BUDGET_MS
                        ):
                            reasons.append(f"{prefix}: audio_deadline_budget_ms exceeds strict cap")
                            cell_errs += 1
                        if entry.get("eof_reached") is not True:
                            reasons.append(f"{prefix}: eof_reached must be true")
                            cell_errs += 1
                        if entry.get("w05_desktop_restored_exact") is not True:
                            reasons.append(f"{prefix}: w05_desktop_restored_exact must be true")
                            cell_errs += 1
                    elif stage == "reopen":
                        if entry.get("reopen_passed") is not True:
                            reasons.append(f"{prefix}: reopen_passed must be true")
                            cell_errs += 1
                    elif stage == "controlled_fault":
                        if entry.get("recovery_verified") is not True:
                            reasons.append(f"{prefix}: recovery_verified must be true")
                            cell_errs += 1

                    if cell_errs == 0:
                        topo_passed += 1
                        coverage["passed_cells"] += 1

        coverage["topologies"][topo] = {
            "passed_cells": topo_passed,
            "required_cells": len(REQUIRED_STAGES)
            * len(REQUIRED_SOURCE_KINDS)
            * len(REQUIRED_INITIAL_DESKTOPS),
        }

    return len(reasons) == 0, reasons, early_rejected, coverage


def audit_licenses_dir(root: Path, label: str, reasons: list[str]) -> list[str]:
    """Check that root/licenses contains valid non-empty notices for all required components."""
    lic_dir = Path(root).absolute() / "licenses"
    if not lic_dir.is_dir() or lic_dir.is_symlink():
        reasons.append(f"p7_02: {label}: missing or invalid licenses/ directory")
        return list(REQUIRED_LICENSE_COMPONENTS.keys())
    try:
        clean_entry(lic_dir)
    except ValueError as exc:
        reasons.append(f"p7_02: {label}: {exc}")
        return list(REQUIRED_LICENSE_COMPONENTS.keys())

    available: dict[str, Path] = {}
    for entry in lic_dir.iterdir():
        if entry.is_symlink():
            reasons.append(f"p7_02: {label}: symlink forbidden in licenses/: {entry.name}")
            continue
        if entry.is_file() and entry.stat().st_size > 0:
            available[entry.name.casefold()] = entry

    missing_components: list[str] = []
    for comp, aliases in REQUIRED_LICENSE_COMPONENTS.items():
        found = any(alias.casefold() in available for alias in aliases)
        if not found:
            missing_components.append(comp)
            reasons.append(f"p7_02: {label}: missing required license notice for {comp}")
    return missing_components


def audit_p7_02_release_compliance(
    candidate_dir: Path,
    *,
    bundle_dir: Path,
    sdk_dir: Path,
    release_receipt_path: Path,
    release_receipt_sha256: str,
    evidence_root: Path,
    r15_manifest: dict,
    review_status: dict,
    expected_candidate_sha256: str | None = None,
    expected_sources: Mapping[str, str] | None = None,
) -> tuple[bool, list[str], int | None, bool]:
    """Audit P7-02 licenses, 7 windows_release evidence types, R15 equivalence, and P0 blockers."""
    reasons: list[str] = []
    early_rejected = False

    # 1. Required component license notices on candidate_dir and sdk_dir.
    audit_licenses_dir(candidate_dir, "candidate", reasons)
    audit_licenses_dir(sdk_dir, "sdk", reasons)

    # 2. Delegate to existing windows_release.qualify() for the 7 independent evidence types.
    try:
        qualified_release = release_gate.qualify(
            Path(bundle_dir).absolute(),
            Path(sdk_dir).absolute(),
            Path(release_receipt_path).absolute(),
            release_receipt_sha256,
            Path(evidence_root).absolute(),
        )
    except (OSError, ValueError, KeyError, TypeError) as exc:
        reasons.append(f"p7_02: windows_release.qualify rejected: {exc}")
        qualified_release = None

    if qualified_release is not None and expected_sources is not None:
        if qualified_release.get("sources") != dict(expected_sources):
            reasons.append("p7_02: windows_release receipt sources do not match final candidate")

    if qualified_release is not None and expected_candidate_sha256 is not None:
        bound_cand = qualified_release.get("candidate_sha256")
        if bound_cand is not None and bound_cand != expected_candidate_sha256:
            reasons.append("p7_02: windows_release receipt candidate_sha256 mismatch")
        for kind in release_gate.EVIDENCE:
            ev_path = Path(evidence_root).absolute() / f"{kind}.json"
            if ev_path.is_file():
                try:
                    claim = json.loads(ev_path.read_text(encoding="utf-8"))
                except (OSError, ValueError):
                    continue
                claim_cand = claim.get("candidate_sha256")
                if claim_cand is not None and claim_cand != expected_candidate_sha256:
                    reasons.append(f"p7_02: evidence {kind} candidate_sha256 mismatch")

    # 3. R15 equivalence & upgrade/rollback retention check.
    if not isinstance(r15_manifest, dict):
        reasons.append("p7_02: r15_manifest must be a JSON object")
    else:
        early_hit = _looks_like_early_trial(r15_manifest)
        if early_hit is not None:
            reasons.append(early_hit)
            early_rejected = True
        if r15_manifest.get("schema") != P7_AUDIT_SCHEMA or r15_manifest.get("kind") != P7_R15_KIND:
            reasons.append("p7_02: invalid r15_manifest schema/kind")
        if expected_candidate_sha256 is not None and r15_manifest.get("candidate_sha256") != expected_candidate_sha256:
            reasons.append("p7_02: r15_manifest candidate_sha256 mismatch")
        domains = r15_manifest.get("domains")
        if not isinstance(domains, dict):
            reasons.append("p7_02: r15_manifest missing domains map")
        else:
            for dom in REQUIRED_R15_DOMAINS:
                dobj = domains.get(dom)
                if not isinstance(dobj, dict) or dobj.get("status") != "passed":
                    reasons.append(f"p7_02: R15 domain not passed: {dom}")
        if r15_manifest.get("video_params_count") != 34:
            reasons.append("p7_02: R15 video_params_count must equal 34")
        for flag in (
            "legacy_settings_preserved",
            "legacy_route_rollback_verified",
            "recovery_pending_preserved",
            "recovery_journal_preserved",
        ):
            if r15_manifest.get(flag) is not True:
                reasons.append(f"p7_02: R15 required invariant failed: {flag}")

    # 4. P0 code review blocker gate (open_p0_blockers == 0).
    open_p0: int | None = None
    if not isinstance(review_status, dict):
        reasons.append("p7_02: review_status must be a JSON object")
    else:
        if review_status.get("schema") != P7_AUDIT_SCHEMA or review_status.get("kind") != P7_REVIEW_KIND:
            reasons.append("p7_02: invalid review_status schema/kind")
        raw_p0 = review_status.get("open_p0_blockers")
        if not _is_strict_int(raw_p0) or raw_p0 < 0:
            reasons.append(f"p7_02: invalid open_p0_blockers value: {raw_p0!r}")
        else:
            open_p0 = raw_p0
            if open_p0 > 0:
                ids = review_status.get("open_p0_ids", [])
                id_suffix = f" ({','.join(str(x) for x in ids)})" if isinstance(ids, list) and ids else ""
                reasons.append(f"p7_02: open_p0_blockers={open_p0} blocks FULL release{id_suffix}")

    return len(reasons) == 0, reasons, open_p0, early_rejected


def evaluate_p7_release_audit(
    *,
    candidate_dir: Path,
    candidate_manifest: dict,
    matrix_receipt: dict,
    bundle_dir: Path,
    sdk_dir: Path,
    release_receipt_path: Path,
    release_receipt_sha256: str,
    evidence_root: Path,
    r15_manifest: dict,
    review_status: dict,
    env: Mapping[str, str] | None = None,
    check_pe: bool = True,
) -> dict:
    """Run full P7-00 + P7-01 + P7-02 independent release qualification audit."""
    p7_00_ok, cand_sha, r0, e0, clean_sources = audit_p7_00_candidate(
        candidate_dir, candidate_manifest, env=env, check_pe=check_pe
    )
    p7_01_ok, r1, e1, coverage = audit_p7_01_matrix(
        matrix_receipt,
        expected_candidate_sha256=cand_sha,
        expected_sources=clean_sources,
    )
    p7_02_ok, r2, open_p0, e2 = audit_p7_02_release_compliance(
        candidate_dir,
        bundle_dir=bundle_dir,
        sdk_dir=sdk_dir,
        release_receipt_path=release_receipt_path,
        release_receipt_sha256=release_receipt_sha256,
        evidence_root=evidence_root,
        r15_manifest=r15_manifest,
        review_status=review_status,
        expected_candidate_sha256=cand_sha,
        expected_sources=clean_sources,
    )
    blocked_reasons = r0 + r1 + r2
    qualified = p7_00_ok and p7_01_ok and p7_02_ok and open_p0 == 0 and not blocked_reasons
    return {
        "schema": P7_AUDIT_SCHEMA,
        "kind": P7_RESULT_KIND,
        "qualified": qualified,
        "status": "qualified" if qualified else "blocked",
        "p7_00_ok": p7_00_ok,
        "p7_01_ok": p7_01_ok,
        "p7_02_ok": p7_02_ok,
        "early_trial_receipt_rejected": e0 or e1 or e2,
        "open_p0_blockers": open_p0,
        "candidate_sha256": cand_sha,
        "blocked_reasons": blocked_reasons,
        "coverage": coverage,
    }


def _load_json(path: Path) -> dict:
    return json.loads(path.read_text(encoding="utf-8"))


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    for name in (
        "candidate-dir",
        "candidate-manifest",
        "matrix-receipt",
        "bundle-dir",
        "sdk-dir",
        "release-receipt",
        "evidence-root",
        "r15-manifest",
        "review-status",
    ):
        parser.add_argument(f"--{name}", type=Path, required=True)
    parser.add_argument("--release-receipt-sha256", required=True)
    parser.add_argument("--no-pe-check", action="store_true")
    args = parser.parse_args(argv)
    try:
        res = evaluate_p7_release_audit(
            candidate_dir=args.candidate_dir,
            candidate_manifest=_load_json(args.candidate_manifest),
            matrix_receipt=_load_json(args.matrix_receipt),
            bundle_dir=args.bundle_dir,
            sdk_dir=args.sdk_dir,
            release_receipt_path=args.release_receipt,
            release_receipt_sha256=args.release_receipt_sha256,
            evidence_root=args.evidence_root,
            r15_manifest=_load_json(args.r15_manifest),
            review_status=_load_json(args.review_status),
            check_pe=not args.no_pe_check,
        )
    except (OSError, ValueError) as exc:
        print(json.dumps({
            "schema": P7_AUDIT_SCHEMA,
            "kind": P7_RESULT_KIND,
            "qualified": False,
            "status": "blocked",
            "blocked_reasons": [str(exc)],
        }, indent=2))
        return 1
    print(json.dumps(res, indent=2))
    return 0 if res["qualified"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
