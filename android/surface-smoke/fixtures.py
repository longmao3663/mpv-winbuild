#!/usr/bin/env python3
"""Stage verified private PXR2 final surfaces and generate a synthetic color chart."""
import argparse
import hashlib
from pathlib import Path
import struct

W = H = 128
PXR_BYTES = 462012
PXR_SHA = {
    "bright": "2c87ccb027ce8d554d99b12b17b02dfce21c7556c42a32dce9bca1278da9164a",
    "dark": "47cd8c93c9916242aaa6b0a79598411d6af7a072cfa38eacfd01cce6412f2c46",
}
RAMP16 = [round(v * 65535) for v in
          (0.0, 0.02, 0.05, 0.08, 0.089, 0.091, 0.10, 0.14, 0.24, 0.50, 0.75, 1.0)]


def extract(path, expected):
    raw = path.read_bytes()
    if len(raw) != PXR_BYTES or hashlib.sha256(raw).hexdigest() != expected:
        raise ValueError(f"unexpected pinned PXR2: {path}")
    if struct.unpack_from("<4sIII", raw) != (b"PXR2", W, H, 1):
        raise ValueError("bad PXR2 shape")
    start = 16 + 20 * W * H
    data = raw[start:start + 8 * W * H]
    if raw[start + 8 * W * H:start + 8 * W * H + 4] != b"TV21":
        raise ValueError("bad PXR2 final surface boundary")
    if any(px[3] != 65535 for px in struct.iter_unpack("<4H", data)):
        raise ValueError("nonopaque fixture")
    return data


def swatch():
    b = bytearray()
    for y in range(H):
        for x in range(W):
            if y < 48:
                rgb = (53000, 19000, 6000) if x < 73 else (2500, 51000, 21000)
            elif y < 92:
                rgb = (8000, 15500, 52200) if x < 39 else (62000, 39000, 3200)
            elif y < 108:
                gray = RAMP16[min(x//10, len(RAMP16)-1)]
                rgb = (gray, gray, gray)
            else:
                rgb = ((x*451+y*123)%65536, (x*123+y*587)%65536, (x*155+y*867)%65536)
            b.extend(struct.pack("<4H", *rgb, 65535))
    return b


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("linked_evidence", type=Path)
    p.add_argument("new_fixture_dir", type=Path)
    a = p.parse_args()
    a.new_fixture_dir.mkdir()
    for name, digest in PXR_SHA.items():
        data = extract(a.linked_evidence/f"android-{name}.pxr", digest)
        (a.new_fixture_dir/f"{name}.rgba16").write_bytes(data)
    (a.new_fixture_dir/"swatch.rgba16").write_bytes(swatch())
    for f in sorted(a.new_fixture_dir.glob("*.rgba16")):
        print(f"{hashlib.sha256(f.read_bytes()).hexdigest()}  {f.name}")


if __name__ == "__main__":
    main()
