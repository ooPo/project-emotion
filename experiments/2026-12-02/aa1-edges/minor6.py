"""Is a minor edge's slope the tallest edge's plus a slope of the span's width, each rounded on
its own? For each minor edge whose slope is pinned to one whole unit (minor5.py's rule), that
slope beside ways of making it from the tallest edge's and the difference.
usage: minor6.py <name>"""
import sys, pickle, collections, math, itertools
from fractions import Fraction as F
name = sys.argv[1]; left = "left" in name; U = 1 << 17
rows = pickle.load(open(f"build/aa1/{name}-rows.pkl", "rb"))
kind, side, edges, _, _ = pickle.load(open(f"build/aa1/{name}.pkl", "rb"))
third = {(f, b): t for f, b, a_, b_, t in edges}
by = collections.OrderedDict()
for r in rows: by.setdefault((r[0], r[1]), []).append(r)
def inward64(s): return (-((-s) // 64) * 64) if left else (s // 64) * 64
def window(v, s, upper):
    lo, hi = -10**15, 10**15
    for frame, band, y, px, d, p, e, inner, outer, a, b in v:
        base = ((y >> 1) * 2 + 1) * s - (1 - (y & 1)) * (-inward64(-s)) if upper else (y >> 1) * 2 * s + (y & 1) * inward64(s)
        if left: A = 2048 * (px + 1) - 16 * p; l, h = (A - 16) * 64 + 1 - base, A * 64 - base
        else: A = 16 * p + 2048 * (px - 1); l, h = A * 64 - base, (A + 16) * 64 - 1 - base
        lo, hi = max(lo, l), min(hi, h)
    return lo, hi
R = {"near": lambda x: int(x + F(1, 2)) if x >= 0 else -int(-x + F(1, 2)), "to0": lambda x: int(abs(x)) * (1 if x >= 0 else -1),
     "down": math.floor, "up": math.ceil, "away": lambda x: math.ceil(abs(x)) * (1 if x >= 0 else -1)}
score = collections.Counter(); n = 0; out = []
for key, v in by.items():
    a, b = v[0][9], v[0][10]; t = third[key]; upper = t[1] > b[1]
    S = F(b[0] - a[0], b[1] - a[1]) * U
    c = int(S); fits = [s for s in range(c - 3, c + 4) if (lambda w: w[0] <= w[1])(window(v, s, upper))]
    if len(fits) != 1: continue
    n += 1
    T = (F(t[0] - a[0], t[1] - a[1]) if upper else F(b[0] - t[0], b[1] - t[1])) * U     # the tallest edge's slope
    O = (F(b[0] - t[0], b[1] - t[1]) if upper else F(t[0] - a[0], t[1] - a[1])) * U     # the other minor edge's
    for (n1, r1), (n2, r2) in itertools.product(R.items(), R.items()):
        score[("tallest " + n1 + " + difference " + n2)] += r1(T) + r2(S - T) == fits[0]
    for n1, r1 in R.items(): score["own slope " + n1] += r1(S) == fits[0]
    out.append((float(S), fits[0], float(T), float(S - T), upper))
print(n, "edges with one slope")
for k, c in sorted(score.items(), key=lambda z: -z[1])[:8]: print("   ", k, c)
for o in out: print(f"   exact {o[0]:10.2f} console {o[1]:6} ({o[1] - o[0]:+.2f})  tallest {o[2]:10.2f}  difference {o[3]:11.2f}  {'upper' if o[4] else 'lower'}")
