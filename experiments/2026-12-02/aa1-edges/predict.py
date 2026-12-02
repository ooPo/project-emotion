"""Scores whole rules, nothing fitted an edge, on the fringe pixels of build/aa1/<name>-rows.pkl:
the slope rounded to 1/2^17 of a pixel a row, rows in pairs, eleven-bit coverage in groups of
four, and the stepper anchored at a vertex less `below`."""
import pickle, sys, collections
from fractions import Fraction as F
name = sys.argv[1]
rows = pickle.load(open(f"build/aa1/{name}-rows.pkl", "rb"))
left = "left" in name
U = 2**17
def rnd(x): return int(x + F(1, 2)) if x >= 0 else -int(-x + F(1, 2))
def score(anchor, below_pos, below_neg):
    ok = 0
    cache = {}
    for frame, band, y, px, d, p, e, inner, outer, a, b in rows:
        if (a, b) not in cache:
            S = F(b[0] - a[0], b[1] - a[1]); s = rnd(S * U)
            D = (-(-abs(s) // 64) * 64) * (1 if s >= 0 else -1)
            if left: g = ((min(a[0], b[0]) // 16) + 1) & ~1
            else: g = ((max(a[0], b[0]) // 16) + 2) & ~1
            v = {"a": a, "b": b, "least": min(a, b), "greatest": max(a, b)}[anchor]
            outward = (s >= 0) == left     # the edge leans away from its own side going down
            cache[(a, b)] = (s, D, g, F(v[0], 16) * U - (below_pos if s >= 0 else below_neg), F(v[1], 16))
        s, D, g, x0, y0 = cache[(a, b)]
        x = x0 + (2 * (y >> 1) - y0) * s + (y & 1) * D
        k = (px - g) % 4
        cov = ((2048 * (px + 1) - k - (x // 64)) >> 4) if left else (((x // 64) - 2048 * (px - 1) + k) >> 4)
        ok += cov == p
    return ok
print("emulator now:", sum(r[5] == r[6] for r in rows), "of", len(rows))
for anchor in ("a", "b", "least", "greatest"):
    print(anchor, " ".join(f"{bp}/{bn}:{score(anchor, bp, bn)}" for bp, bn in ((0, 0), (32, 32), (64, 64), (96, 96), (64, 0), (64, 32), (0, 64), (32, 64))))
