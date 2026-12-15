#!/usr/bin/env python3
"""Fail-closed G6 local log validator. Synthetic evidence is not MediaCodec evidence."""
import argparse
import hashlib
import json
import re
from pathlib import Path


def records(log, label):
    needle = re.compile(r"(?<![A-Za-z0-9_])" + re.escape(label) + r" ")
    result = []
    for n, line in enumerate(log.splitlines()):
        match = needle.search(line)
        if match:
            result.append((n, dict(re.findall(r"([a-zA-Z0-9_]+)=(\S+)", line[match.end():]))))
    return result


def fields(row, **items):
    assert all(row.get(k) == str(v) for k, v in items.items()), (row, items)


def vendor(log):
    assert len(records(log, "G6_RESULT")) == 1
    fields(records(log, "G6_RESULT")[0][1], mode="vendor", status="NO_VENDOR_MAIN10_P010", epochs=1)
    assert records(log, "G6_INPUT")
    assert records(log, "G6_CANDIDATE")
    assert all(row.get("eligible") == "false" for _, row in records(log, "G6_CANDIDATE"))
    assert len(records(log, "G6_RUN_RESULT")) == 1
    fields(records(log, "G6_RUN_RESULT")[0][1], epoch=1, origin="vendor_mediacodec",
           codec="none", staged=0, presented=0, codec_eos="false", cleanup="ok")
    for forbidden in ("G6_CODEC", "G6_CODEC_DRAIN", "G6_LEASE_RELEASED", "G6_STAGED", "G6_NATIVE_START",
                      "G6_PRESENT_QUEUED", "G6_CAPTURE", "G6_SYNTHETIC_BOUNDARY"):
        assert not records(log, forbidden), forbidden
    assert len(records(log, "G6_SURFACE_JOINED")) == 1
    fields(records(log, "G6_SURFACE_JOINED")[0][1], epoch=1, expected="true",
           status="NO_VENDOR_MAIN10_P010")
    print("PASS: actual API35 vendor selection is fail-closed (zero decode, no native start/submit, no fallback).")


def synthetic(log, reference):
    data = reference.read_bytes()
    assert hashlib.sha256(data).hexdigest() == "3ff2cec4255f39034e5619af30fc7099baf569dc9cc81ee8b8b7599046a2c686"
    oracle = json.loads(data)["records"]
    expected = [(e, i) for e in (1, 2) for i in (1, 2, 3)]
    stage, present, pixels = [records(log, key) for key in ("G6_STAGED", "G6_PRESENT_QUEUED", "G6_CAPTURE")]
    for seq in (stage, present, pixels):
        assert [(int(row["epoch"]), int(row["ordinal"])) for _, row in seq] == expected, seq
    first_epoch_hashes = []
    windows = records(log, "WSI")
    assert len(windows) == 2
    for idx, ((st_line, st), (pr_line, pr), (px_line, px)) in enumerate(zip(stage, present, pixels)):
        epoch, i = expected[idx]
        ref = oracle[i - 1]
        fmt = windows[epoch - 1][1]
        fields(fmt, epoch=epoch, extent="384x128", colorspace=0, present_fences=1)
        assert fmt["format"] in ("43", "50", "37", "44")
        fields(st, origin="synthetic_planes", visible="1920x640", bytes=3686400,
               mapped_p010=1, sha256_match=1, raw_spool=0, queued=0)
        fields(pr, origin="synthetic_planes", eos=int(i == 3), previous=ref["previous"],
               reduced=ref["reduced"], early=ref["early"], target=ref["target"],
               stats_readback=5780, rgba_readback=0, direct_final_view=fmt["final_view"],
               window_format=fmt["format"])
        assert abs(int(st["pts_us"]) - ref["pts_us_floor"]) <= 1
        assert st["pts_us"] == pr["pts_us"]
        assert float.fromhex(pr["scalar"]) == float.fromhex(ref["scalar_hex"])
        assert st_line < pr_line < px_line
        assert i == 3 or px_line < stage[idx + 1][0]
        assert int(px["samples"]) == 36 and 0 <= int(px["max_rgb"]) <= 1
        digest = px["rgba_sha256"]
        assert re.fullmatch(r"[0-9a-f]{64}", digest)
        if epoch == 1:
            first_epoch_hashes.append(digest)
        else:
            assert first_epoch_hashes[i - 1] == digest, f"nonidentical restart frame {i}"
    assert len(set(first_epoch_hashes)) == 3
    for key in ("G6_RUN_RESULT", "STOP", "G6_SURFACE_JOINED", "G6_GUARDS", "G6_SYNTHETIC_BOUNDARY"):
        seq = records(log, key)
        assert len(seq) == 2, (key, seq)
        for i, (_, row) in enumerate(seq, 1):
            fields(row, epoch=i)
            if key == "G6_RUN_RESULT":
                fields(row, origin="synthetic_planes", status="SYNTHETIC_JNI_PASS",
                       staged=3, presented=3, codec="none", codec_eos="false", cleanup="ok")
            elif key == "STOP":
                fields(row, successful_ordinals=3, retired=1)
            elif key == "G6_SURFACE_JOINED":
                fields(row, expected="true", status="SYNTHETIC_JNI_PASS")
            elif key == "G6_GUARDS":
                fields(row, stale=-3, commit_without_stage=-4)
            else:
                fields(row, frames=3, not_codec_eos=1)
    for wrong_origin in ("G6_CODEC", "G6_CODEC_DRAIN", "G6_LEASE_RELEASED"):
        assert not records(log, wrong_origin), wrong_origin
    assert len(records(log, "G6_RESULT")) == 1
    fields(records(log, "G6_RESULT")[0][1], mode="synthetic", status="SYNTHETIC_JNI_PASS", epochs=2)
    print("PASS: private synthetic JNI/WSI only, 6 × 36 independently matched display pixels, repeated frame hashes, exact controller metadata and safe retirement.")


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("mode", choices=("vendor", "synthetic"))
    p.add_argument("log", type=Path)
    p.add_argument("display", type=Path)
    a = p.parse_args()
    log = a.log.read_text(errors="replace")
    if a.mode == "vendor":
        vendor(log)
    else:
        synthetic(log, a.display)


if __name__ == "__main__":
    main()
