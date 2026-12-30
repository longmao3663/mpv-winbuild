"""Windows P5C dual-topology controlled longplay acceptance validator (P5-05).

Validates controlled full-film TV-led acceptance receipts covering:
- Prerequisites: MUST pass windows_trial_gate.evaluate_trial_gate() first
- Dual topologies: `direct_sony_a80k` AND `avr_jbl_avr1000`
- Dual initial desktops per topology: `sdr_rgb_full_8b` AND `hdr10_ycbcr422_limited_12b`
- W-04: passed_w04_8660_checkpoint == True, audio_deadline_errors == 0,
        tolerance_relaxed == False (never 3000 ms)
- Lifecycle: eof_reached == True, reopen_passed == True,
             audio_endpoint_rebuild_passed == True
- W-05: 7-step recovery trace complete & monotonic,
        w05_desktop_restored_exact == True, recovery_pending == False,
        no_signal_observed == False, physical_confirmed == True

Any missing topology/desktop, deadline error, relaxed tolerance, no-signal,
or unknown recovery strictly blocks promotion to P6.
"""
from __future__ import annotations

import argparse
import json
from pathlib import Path
import sys

import windows_trial_gate as trial_gate

REQUIRED_TOPOLOGIES = ("direct_sony_a80k", "avr_jbl_avr1000")
REQUIRED_INITIAL_DESKTOPS = ("sdr_rgb_full_8b", "hdr10_ycbcr422_limited_12b")
REQUIRED_W05_STEPS = (
    "stop",
    "drain",
    "claim",
    "restore",
    "readback_1",
    "readback_2",
    "finalize",
)
W04_CHECKPOINT_FRAME = 8660
MAX_STRICT_AUDIO_DEADLINE_BUDGET_MS = 250.0


def _validate_w05_trace(trace: object, prefix: str, blockers: list[str]) -> None:
    if not isinstance(trace, dict):
        blockers.append(f"{prefix}: missing w05_trace object")
        return
    if trace.get("desktop_recovery_verdict") != "restored_exact":
        blockers.append(
            f"{prefix}: w05_trace.desktop_recovery_verdict must be restored_exact "
            f"(got {trace.get('desktop_recovery_verdict')!r})"
        )
    steps = trace.get("steps")
    if not isinstance(steps, list) or len(steps) != len(REQUIRED_W05_STEPS):
        blockers.append(f"{prefix}: w05_trace.steps must contain all 7 ordered steps")
        return
    prev_end = 0
    for expected_name, rec in zip(REQUIRED_W05_STEPS, steps):
        if not isinstance(rec, dict) or rec.get("step") != expected_name:
            blockers.append(f"{prefix}: w05_trace step order mismatch (expected {expected_name})")
            return
        if rec.get("ok") is not True:
            blockers.append(
                f"{prefix}: w05_trace step {expected_name} failed "
                f"({rec.get('failure_reason')})"
            )
        start_us = rec.get("start_monotonic_us")
        end_us = rec.get("end_monotonic_us")
        if (
            not isinstance(start_us, int)
            or isinstance(start_us, bool)
            or not isinstance(end_us, int)
            or isinstance(end_us, bool)
            or start_us <= 0
            or end_us < start_us
            or start_us < prev_end
        ):
            blockers.append(f"{prefix}: w05_trace step {expected_name} invalid monotonic timestamps")
        else:
            prev_end = end_us


def _validate_run_receipt(run: object, topo: str, desktop: str, blockers: list[str]) -> None:
    prefix = f"{topo}/{desktop}"
    if not isinstance(run, dict):
        blockers.append(f"{prefix}: receipt must be a JSON object")
        return

    if run.get("initial_desktop") != desktop:
        blockers.append(f"{prefix}: initial_desktop mismatch (got {run.get('initial_desktop')!r})")

    total_frames = run.get("total_frames")
    if not isinstance(total_frames, int) or isinstance(total_frames, bool) or total_frames <= W04_CHECKPOINT_FRAME:
        blockers.append(f"{prefix}: total_frames must be > {W04_CHECKPOINT_FRAME} (got {total_frames!r})")

    if run.get("passed_w04_8660_checkpoint") is not True:
        blockers.append(f"{prefix}: passed_w04_8660_checkpoint must be true")

    dl_errs = run.get("audio_deadline_errors")
    if not isinstance(dl_errs, int) or isinstance(dl_errs, bool) or dl_errs != 0:
        blockers.append(f"{prefix}: audio_deadline_errors must be 0 (got {dl_errs!r})")

    if run.get("tolerance_relaxed") is not False:
        blockers.append(f"{prefix}: tolerance_relaxed must be false (no 3000ms relaxation)")

    budget = run.get("audio_deadline_budget_ms", 120.0)
    if not isinstance(budget, (int, float)) or isinstance(budget, bool) or budget > MAX_STRICT_AUDIO_DEADLINE_BUDGET_MS:
        blockers.append(
            f"{prefix}: audio_deadline_budget_ms exceeds strict cap "
            f"{MAX_STRICT_AUDIO_DEADLINE_BUDGET_MS} ms (got {budget!r})"
        )

    for field in (
        "eof_reached",
        "reopen_passed",
        "audio_endpoint_rebuild_passed",
        "w05_desktop_restored_exact",
        "physical_confirmed",
    ):
        if run.get(field) is not True:
            blockers.append(f"{prefix}: {field} must be true")

    if run.get("no_signal_observed") is not False:
        blockers.append(f"{prefix}: no_signal_observed must be false")

    if run.get("recovery_pending") is not False:
        blockers.append(f"{prefix}: recovery_pending must be false")

    _validate_w05_trace(run.get("w05_trace"), prefix, blockers)


def evaluate_p5c_acceptance(
    candidate_dir: Path,
    gate_manifest: dict,
    acceptance_receipt: dict,
) -> dict:
    """Validates P5C dual-topology controlled acceptance receipt."""
    blockers: list[str] = []

    gate_res = trial_gate.evaluate_trial_gate(candidate_dir, gate_manifest)
    if not gate_res.get("ok"):
        return {
            "ok": False,
            "promote_to_p6": False,
            "trial_gate": gate_res,
            "blockers": [f"trial_gate_failed: {gate_res.get('reason')}"],
        }

    if not isinstance(acceptance_receipt, dict):
        return {
            "ok": False,
            "promote_to_p6": False,
            "trial_gate": gate_res,
            "blockers": ["acceptance_receipt must be a JSON object"],
        }

    if acceptance_receipt.get("schema") != 1:
        blockers.append("unsupported P5C acceptance receipt schema")
    if acceptance_receipt.get("kind") != "yu-p5c-dual-topology-acceptance":
        blockers.append("invalid P5C acceptance receipt kind")

    topos = acceptance_receipt.get("topologies")
    if not isinstance(topos, dict):
        blockers.append("missing topologies map")
    else:
        for topo in REQUIRED_TOPOLOGIES:
            if topo not in topos or not isinstance(topos[topo], dict):
                blockers.append(f"missing required topology: {topo}")
                continue
            runs = topos[topo].get("runs")
            if not isinstance(runs, dict):
                blockers.append(f"{topo}: missing runs map")
                continue
            for desktop in REQUIRED_INITIAL_DESKTOPS:
                if desktop not in runs:
                    blockers.append(f"{topo}: missing required initial desktop run: {desktop}")
                    continue
                _validate_run_receipt(runs[desktop], topo, desktop, blockers)

    ok = len(blockers) == 0
    return {
        "ok": ok,
        "promote_to_p6": ok,
        "full_release_qualified": False,  # P5C NEVER grants FULL release.
        "trial_gate": gate_res,
        "blockers": blockers,
    }


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--candidate-dir", type=Path, required=True)
    parser.add_argument("--gate-manifest", type=Path, required=True)
    parser.add_argument("--receipt", type=Path, required=True)
    args = parser.parse_args()
    try:
        gm = json.loads(args.gate_manifest.read_text(encoding="utf-8"))
        rec = json.loads(args.receipt.read_text(encoding="utf-8"))
    except (OSError, ValueError) as exc:
        print(json.dumps({"ok": False, "promote_to_p6": False, "blockers": [str(exc)]}, indent=2))
        return 1
    res = evaluate_p5c_acceptance(args.candidate_dir, gm, rec)
    print(json.dumps(res, indent=2))
    return 0 if res["ok"] else 1


if __name__ == "__main__":
    sys.exit(main())
