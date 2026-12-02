"""Is a minor edge's slope dx times a reciprocal of dy held to a few bits? For the edges with
one slope (minor6.py), each reciprocal 2^(17 + k) / dy rounded down, up or to nearest, times
|dx| and cut or rounded back to 1/2^17: how many edges' slopes it gives.
usage: minor7.py <name>"""
import sys, pickle, collections, itertools
from fractions import Fraction as F
name = sys.argv[1]; left = "left" in name
rows = pickle.load(open(f"build/aa1/{name}-rows.pkl", "rb"))
kind, side, edges, _, _ = pickle.load(open(f"build/aa1/{name}.pkl", "rb"))
third = {(f, b): t for f, b, a_, b_, t in edges}
by = collections.OrderedDict()
for r in rows: by.setdefault((r[0], r[1]), []).append(r)
sys.argv = sys.argv[:2]
from minor6 import window
pinned = []
for key, v in by.items():
    a, b = v[0][9], v[0][10]; t = third[key]; upper = t[1] > b[1]
    c = int(F(b[0] - a[0], b[1] - a[1]) * (1 << 17))
    fits = [s for s in range(c - 3, c + 4) if (lambda w: w[0] <= w[1])(window(v, s, upper))]
    if len(fits) == 1: pinned.append((b[0] - a[0], b[1] - a[1], fits[0]))
res = []
for k, rr, back in itertools.product(range(0, 16), ("down", "up", "near"), ("cut", "near")):
    ok = 0
    for dx, dy, s in pinned:
        num = 1 << (17 + k)
        r = num // dy if rr == "down" else -(-num // dy) if rr == "up" else (2 * num + dy) // (2 * dy)
        m = abs(dx) * r
        got = (m >> k) if back == "cut" else ((m + ((1 << k) >> 1)) >> k)
        ok += got * (1 if dx >= 0 else -1) == s
    res.append((ok, k, rr, back))
print(len(pinned), "edges")
for r in sorted(res, reverse=True)[:10]: print("  ", r)
