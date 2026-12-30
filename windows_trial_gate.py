"""Controlled signed physical-trial candidate gate (P5B / P5-04).

Strictly isolates QA offscreen builds from controlled signed physical-trial
candidates. Never mints signatures, never enables physical HDMI output without
verified signature identity, exact SHA256 bindings, endpoint allow-list,
recovery owner and stop plan. Controlled trial eligibility NEVER implies
FULL release qualification (which separately requires windows_release.py check).
"""
from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path
import re
import sys

_HEX64 = re.compile(r"^[a-f0-9]{64}$")
_REQUIRED_TRIAL_FIELDS = (
    "schema",
    "kind",
    "build_profile",
    "signature_verified",
    "signer_identity",
    "worker_sha256",
    "guardian_sha256",
    "manifest_sha256",
    "endpoint_allowlist",
    "recovery_owner",
    "stop_plan",
    "qa_marker_present",
    "source_build_receipt_sha256",
)


def _sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def _fail(msg: str) -> dict:
    return {
        "ok": False,
        "controlled_trial_allowed": False,
        "physical_output_allowed": False,
        "offscreen_only": True,
        "full_release_qualified": False,
        "reason": msg,
    }


def evaluate_trial_gate(
    candidate_dir: Path,
    gate_manifest: dict,
    *,
    worker_rel: str = "mpv.exe",
    guardian_rel: str = "yu-display-guardian.exe",
    manifest_rel: str = "worker-manifest.json",
    qa_marker_rel: str = "data/windows-dv/native-qa-sdk.json",
) -> dict:
    """Evaluates whether a candidate directory may run controlled signed trials.

    Fails closed to `offscreen_only=True` and `physical_output_allowed=False`
    on ANY mismatch, missing field, QA marker tampering, or unsigned state.
    """
    if not isinstance(gate_manifest, dict):
        return _fail("gate_manifest must be a JSON object")

    missing = [k for k in _REQUIRED_TRIAL_FIELDS if k not in gate_manifest]
    if missing:
        return _fail(f"missing required gate fields: {','.join(missing)}")

    if gate_manifest.get("schema") != 1:
        return _fail("unsupported controlled_trial_gate schema")

    if gate_manifest.get("kind") != "yu-controlled-signed-trial-gate":
        return _fail("invalid controlled_trial_gate kind")

    profile = gate_manifest.get("build_profile")
    qa_marker_on_disk = (candidate_dir / qa_marker_rel).exists()

    # Explicitly reject QA marker stripping / masquerading as signed or full.
    if gate_manifest.get("qa_marker_present") is True or qa_marker_on_disk:
        if profile != "qa":
            return _fail(
                "qa_marker_detected_cannot_masquerade_as_signed_or_full"
            )
        return _fail("qa_profile_forced_offscreen_only")

    if profile == "qa":
        return _fail("qa_profile_forced_offscreen_only")

    if profile != "controlled_trial":
        return _fail(f"invalid build_profile for trial gate: {profile}")

    # Detect stripped QA marker: manifest claims no QA marker, check worker-manifest profile.
    manifest_path = candidate_dir / manifest_rel
    worker_path = candidate_dir / worker_rel
    guardian_path = candidate_dir / guardian_rel
    for label, p in (
        ("worker", worker_path),
        ("guardian", guardian_path),
        ("manifest", manifest_path),
    ):
        if not p.is_file():
            return _fail(f"missing candidate artifact: {label}")

    try:
        wm = json.loads(manifest_path.read_text(encoding="utf-8"))
    except (OSError, ValueError) as exc:
        return _fail(f"unreadable worker manifest: {exc}")

    if wm.get("profile") == "qa" or wm.get("qa_only") is True:
        return _fail(
            "qa_marker_stripped_manifest_still_declares_qa_build"
        )

    # Signature identity check.
    if gate_manifest.get("signature_verified") is not True:
        return _fail("signature_not_verified")
    signer = gate_manifest.get("signer_identity")
    if not isinstance(signer, str) or not signer.strip():
        return _fail("missing_signer_identity")

    # Same-source build receipt SHA256 required.
    receipt_sha = gate_manifest.get("source_build_receipt_sha256")
    if not isinstance(receipt_sha, str) or not _HEX64.match(receipt_sha):
        return _fail("invalid_source_build_receipt_sha256")

    # Exact binary & manifest SHA256 checks.
    for key, path in (
        ("worker_sha256", worker_path),
        ("guardian_sha256", guardian_path),
        ("manifest_sha256", manifest_path),
    ):
        expected = gate_manifest.get(key)
        if not isinstance(expected, str) or not _HEX64.match(expected):
            return _fail(f"invalid_{key}")
        actual = _sha256_file(path)
        if actual != expected:
            return _fail(f"{key}_mismatch")

    # Locked endpoint allowlist, recovery owner and stop plan required.
    allowlist = gate_manifest.get("endpoint_allowlist")
    if not isinstance(allowlist, list) or not allowlist or not all(
        isinstance(x, str) and x.strip() for x in allowlist
    ):
        return _fail("missing_or_empty_endpoint_allowlist")

    recovery_owner = gate_manifest.get("recovery_owner")
    if not isinstance(recovery_owner, str) or not recovery_owner.strip():
        return _fail("missing_recovery_owner")

    stop_plan = gate_manifest.get("stop_plan")
    if not isinstance(stop_plan, str) or not stop_plan.strip():
        return _fail("missing_stop_plan")

    return {
        "ok": True,
        "controlled_trial_allowed": True,
        "physical_output_allowed": True,
        "offscreen_only": False,
        "full_release_qualified": False,  # Trial gate NEVER grants FULL release.
        "signer_identity": signer.strip(),
        "endpoint_allowlist": [x.strip() for x in allowlist],
        "recovery_owner": recovery_owner.strip(),
        "reason": "qualified_for_controlled_physical_trial_only",
    }


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--candidate-dir", type=Path, required=True)
    parser.add_argument("--gate-manifest", type=Path, required=True)
    args = parser.parse_args()
    try:
        manifest = json.loads(args.gate_manifest.read_text(encoding="utf-8"))
    except (OSError, ValueError) as exc:
        print(json.dumps(_fail(f"cannot read gate manifest: {exc}"), indent=2))
        return 1
    result = evaluate_trial_gate(args.candidate_dir, manifest)
    print(json.dumps(result, indent=2))
    return 0 if result["ok"] else 1


if __name__ == "__main__":
    sys.exit(main())
