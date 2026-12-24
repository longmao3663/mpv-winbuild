# SPDX-License-Identifier: MIT
"""Create malformed/reuse fixtures from already synthetic Dolby Vision QA clips."""
from pathlib import Path
import argparse
import re
p = argparse.ArgumentParser(description=__doc__)
p.add_argument("--fixtures", type=Path, required=True)
p.add_argument("--output", type=Path, required=True)
a = p.parse_args()
fixtures = a.fixtures.resolve(strict=True)
out = a.output.resolve(strict=True)
for name in ["p5", "p7mel", "p7fel", "p81", "p84"]:
    src = (fixtures / (name + ".hevc")).read_bytes()
    starts = list(re.finditer(b'\x00\x00(?:\x00)?\x01', src))
    rpus = [(i, m.start(), m.end()) for i, m in enumerate(starts)
            if ((src[m.end()] >> 1) & 63) == 62]
    i, _, end = rpus[1]
    (out / (name + "-invalid-second.hevc")).write_bytes(
        src[:end + 2] + b'\x19\x08' + src[starts[i + 1].start():])
    if name != "p5":
        continue
    i, _, end = rpus[0]
    raw = re.sub(b'\x00\x00\x03', b'\x00\x00', src[end + 2:starts[i + 1].start()])
    bits = ''.join(f'{v:08b}' for v in raw)
    pos = 8

    def take(n):
        global pos
        v = int(bits[pos:pos + n], 2)
        pos += n
        return v

    def ue():
        z = 0
        while take(1) == 0:
            z += 1
        return (1 << z) - 1 + (take(z) if z else 0)

    # Known QA P5 header: self-contained sequence info and VDR id 0.
    assert take(6) == 2
    fmt = take(11)
    take(4)
    take(4)
    assert take(1) == 1
    take(1)
    if take(2) == 0:
        ue()
    take(2)
    take(1)
    assert not (fmt & 0x700)
    ue()
    ue()
    ue()
    take(1)
    assert take(3) == 0
    take(1)
    take(1)
    prefix = bits[:pos]
    assert take(1) == 1 and take(1) == 0 and ue() == 0
    # No new DM data, reuse known VDR id 0 (ue(0)).
    b = prefix + '011'
    b += '0' * ((-len(b)) % 8)
    reuse = bytes(int(b[j:j + 8], 2) for j in range(0, len(b), 8))
    crc = 0xffffffff
    for v in reuse[1:]:
        crc ^= v << 24
        for _ in range(8):
            crc = ((crc << 1) & 0xffffffff) ^ (0x04c11db7 if crc & 0x80000000 else 0)
    reuse += crc.to_bytes(4, 'big') + b'\x80'

    def escape(rbsp):
        result = bytearray()
        zeros = 0
        for v in rbsp:
            if zeros >= 2 and v <= 3:
                result.append(3)
                zeros = 0
            result.append(v)
            zeros = zeros + 1 if v == 0 else 0
        return bytes(result)

    (out / "p5-raw.rpu").write_bytes(raw)
    (out / "p5-reuse.rpu").write_bytes(reuse)
    data = bytearray(src)
    for k, value in [(3, None), (2, escape(reuse)), (1, b'\x19\x08')]:
        i, start, end = rpus[k]
        if value is None:
            data[start:starts[i+1].start()] = b''
        else:
            data[end+2:starts[i+1].start()] = value
    (out / "p5-invalid-reuse-norpu.hevc").write_bytes(data)
