import sys, random, collections
from fractions import Fraction as Fr
sys.path.insert(0, "experiments/models")
from efu_ask import *
rng = random.Random("ercpr 1")
def word(m, e=127, s=0): return (s << 31) | (e << 23) | (m & 0x7FFFFF)
A = [word(k) for k in range(2048)]
B = [word(rng.getrandbits(23)) for _ in range(8000)]
C = [word(m, e) for m in (0, 1, 0x400000, 0x555555, 0x7FFFFF, 0x123456) for e in (1, 60, 100, 126, 127, 128, 150, 200, 253, 254)]
res = {}
for name, ws in (("A", A), ("B", B), ("C", C)):
    res[name] = ask("ercpr", [(w, 0, 0, 0) for w in ws])
def err(w, r):
    """The result less the exact reciprocal, in units of the result's last place."""
    m = (w & 0x7FFFFF) | 0x800000; e = (w >> 23 & 0xFF)
    rm = (r & 0x7FFFFF) | 0x800000; re = (r >> 23 & 0xFF)
    x = Fr(m, 1 << 23) * Fr(2) ** (e - 127); got = Fr(rm, 1 << 23) * Fr(2) ** (re - 127)
    return float((got - 1 / x) / (Fr(2) ** (re - 127 - 23)))
for name, ws in (("A", A), ("B", B)):
    es = [err(w, r) for w, r in zip(ws, res[name])]
    hist = collections.Counter(round(e * 10) / 10 for e in es)
    print(name, "error in ulps (result - exact): min %.3f max %.3f" % (min(es), max(es)))
    print("  ", sorted(hist.items()))
print("C: exponent dependence (mantissa, exp -> result word, err)")
for w, r in zip(C, res["C"]):
    print("  %06x e=%3d -> %08x  err %+.3f" % (w & 0x7FFFFF, w >> 23 & 0xFF, r, err(w, r) if 0 < (r >> 23 & 0xFF) < 255 else float("nan")))
print("A: k -> result mantissa (as 2^24 - r for the [0.5,1) binade), exact, err")
for k in list(range(0, 40)) + [100, 101, 1000, 1001, 2046, 2047]:
    r = res["A"][k]; rm = (r & 0x7FFFFF) | 0x800000
    exact = Fr(1 << 47, (1 << 23) + k) if k else Fr(1 << 23)       # reciprocal scaled to 24-bit mantissa in [2^23, 2^24)
    print("  k=%4d  r=%06x  2^24-r=%5d  exact 2^24-r = %.4f  err %+.3f" % (k, rm, (1 << 24) - rm if k else 0, float((1 << 24) - exact) if k else 0, err(A[k], r)))
print("B: by the mantissa's top 5 bits: n, min, mean, max of err")
bins = collections.defaultdict(list)
for w, r in zip(B, res["B"]): bins[(w & 0x7FFFFF) >> 18].append(err(w, r))
for b in sorted(bins):
    v = bins[b]; print("  %2d  n=%3d  min %+.3f  mean %+.3f  max %+.3f" % (b, len(v), min(v), sum(v) / len(v), max(v)))
