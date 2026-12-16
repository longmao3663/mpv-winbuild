"""Independent 50-digit reference: compare quantization thresholds, not double pow."""
import bisect
from decimal import Decimal as D, getcontext
import sys
getcontext().prec = 50
thresholds = []
for index in range(1023):
    m = ((index + D(".5")) / 1023) ** (D(32)/2523)
    lum = (max(m - D(3424)/4096,0) / (D(2413)/128 - D(2392)/128*m)) ** (D(16384)/2610)
    thresholds.append(10000 * lum)
actual = [int(x) for x in sys.stdin]
assert len(actual) == 10001
for nit, code in enumerate(actual):
    assert bisect.bisect_right(thresholds, nit) == code, (nit, code)
assert bisect.bisect_right(thresholds, D(".1")) == 64
print("Decimal ST 2084 PASS: 10001 whole-nit values and 0.1 nit")
