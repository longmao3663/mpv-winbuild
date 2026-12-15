#!/usr/bin/env python3
"""Compare sRGB PixelCopy RGBA8 with gamma-2.4 / BT.709 source, without image heuristics."""
import argparse
import math
from pathlib import Path
import struct

W = H = 128


def quantify(v):
    return min(255, max(0, int(v * 255 + 0.5)))


def expect(px, bypass=False):
    out = []
    for code in px[:3]:
        v = code/65535
        linear = v ** 2.4
        s = 12.92*linear if linear <= 0.0031308 else 1.055*linear**(1/2.4)-0.055
        out.append(quantify(v if bypass else s))
    return (*out, 255)


def read_src(d, name):
    raw = (d/f"{name}.rgba16").read_bytes()
    assert len(raw) == W*H*8, name
    return tuple(struct.iter_unpack("<4H", raw))


def read_capture(d, name):
    raw = (d/f"{name}.rgba8").read_bytes()
    assert len(raw) == W*H*4 and all(x==255 for x in raw[3::4]), name
    return tuple(struct.iter_unpack("<4B", raw))


def compare(label, source, got, bypass=False, strict=True):
    ds = [abs(a-b) for src,p in zip(source,got) for a,b in zip(expect(src,bypass)[:3],p[:3])]
    maximum = max(ds)
    counts = sum(d!=0 for d in ds)
    over = sum(d>1 for d in ds)
    print(f"{label}: {W*H:,} pixels / {W*H*3:,} RGB components; "
          f"diff={counts}, max={maximum} 8-bit codes, >1={over}, RMS={math.sqrt(sum(d*d for d in ds)/len(ds)):.5f}")
    if strict:
        assert maximum <= 1, f"{label}: outside 1-code rounding budget"
    return maximum, over


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("fixture_dir", type=Path)
    p.add_argument("capture_dir", type=Path)
    a = p.parse_args()
    inputs = {name:read_src(a.fixture_dir,name) for name in ("swatch","bright","dark")}
    captures = {name:read_capture(a.capture_dir,name) for name in
                ("swatch","wrong-tag","bright","dark","bright-recreated")}
    compare("orientation / RGB swatches / transfer",inputs["swatch"],captures["swatch"])
    compare("bad gamma tag measured against its own raw curve",inputs["swatch"],captures["wrong-tag"],bypass=True)
    maximum, over = compare("bad gamma tag measured against correct transfer",inputs["swatch"],captures["wrong-tag"],strict=False)
    assert maximum >= 8 and over > 500, "negative control did not expose bad color tagging"
    for name in ("bright","dark","bright-recreated"):
        compare(name,inputs["bright" if name=="bright-recreated" else name],captures[name])
    assert captures["bright"] != captures["dark"], "same bright/dark output"
    assert captures["bright"] == captures["bright-recreated"], "surface recreate changed output"
    for x,y in ((8,8),(105,12),(15,78),(103,80)):
        i=y*W+x
        print(f"asymmetric swatch ({x},{y}) RGB expected={expect(inputs['swatch'][i])[:3]} actual={captures['swatch'][i][:3]}")
    ramp=[(min(10*j+3,126),100) for j in range(12)]
    normal=[captures["swatch"][y*W+x][0] for x,y in ramp]
    wrong=[captures["wrong-tag"][y*W+x][0] for x,y in ramp]
    expected=[expect(inputs["swatch"][y*W+x])[0] for x,y in ramp]
    print(f"gray chart correct={normal} expected={expected} wrong-tag={wrong}")
    assert normal==sorted(normal) and max(abs(a-b) for a,b in zip(normal,expected))<=1
    print("PASS: asymmetric colors/orientation, one gamma-to-sRGB conversion, bad-tag control, bright/dark and byte-identical recreate")


if __name__ == "__main__":
    main()
