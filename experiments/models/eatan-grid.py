"""EATANxy on the console with the series' argument t set exactly.

EATANxy is the arctangent of y / x by the series in t = (y - x) / (y + x). With y = 1 + t and
x = 1 - t, for t a multiple of 2^-23, the difference is 2t and the sum 2, both exact, and the
quotient t exactly. So the console can be asked for the series at any such t: here a grid of
2,049 from -1 to 1, and t = -1 + 2^-j, where the result is small and shows the sum's low bits.
The answers go to build/efu/eatan-grid.pkl as (t as a fraction's numerator over 2^23, result).
"""
import pickle, struct, sys
from fractions import Fraction as F
sys.path.insert(0, "experiments/models")
import efu_ask

f = lambda v: struct.unpack("<I", struct.pack("<f", v))[0]
ts = [F(m, 1024) for m in range(-1024, 1025)]
ts += [F(-1) + F(1, 2 ** j) for j in range(11, 24)] + [F(1) - F(1, 2 ** j) for j in range(11, 24)]
quads = []
for t in ts:
    y, x = float(1 + t), float(1 - t)
    assert F(y) == 1 + t and F(x) == 1 - t
    quads.append((f(x), f(y), 0, 0))
results = efu_ask.ask("eatanxy", quads)
pickle.dump([(t, r) for t, r in zip(ts, results)], open("build/efu/eatan-grid.pkl", "wb"))
by_t = dict(zip(ts, results))
print(f"t = 0: {by_t[F(0)]:08x}   t = -1: {by_t[F(-1)]:08x}   t = 1: {by_t[F(1)]:08x}   "
      f"t = 1/2: {by_t[F(1, 2)]:08x}")
