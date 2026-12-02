"""Tries rules for each edge's constant: the edge's x at a starting row cut down to a step of
1/2^q of a pixel, and the slope cut to 1/2^s of a pixel a row, with the groups of four. Counts
the rows whose coverage each rule gives."""
import pickle, sys, math, collections
from fractions import Fraction as F
name = sys.argv[1]
rows = pickle.load(open(f"build/aa1/{name}-rows.pkl", "rb"))
edges = collections.defaultdict(list)
for frame, band, y, px, d, p, e, inner, outer, a, b in rows: edges[(a, b)].append((y, px, p))
def score(q, s, start, round_x=math.floor, round_s=math.floor):
    ok = 0
    for (a, b), v in edges.items():
        S = F(b[0] - a[0], b[1] - a[1])                    # pixels a row
        y0 = {"first": -((-a[1]) // 16), "zero": 0}[start]   # the first row at or below a
        X0 = (F(a[0]) + (y0 * 16 - a[1]) * S) / 16
        X0q = F(round_x(X0 * 2**q), 2**q) if q else X0
        Sq = F(round_s(S * 2**s), 2**s) if s else S
        g = ((min(a[0], b[0]) // 16) + 1) & ~1
        for y, px, p in v:
            x = X0q + (y - y0) * Sq
            ok += math.floor(128 * (px + 1 - x) - F((px - g) % 4, 16)) == p
    return ok
print("exact x and slope:", score(0, 0, "first"))
for q in (8, 9, 10, 11, 12, 13, 14, 16):
    print(f"x to 1/2^{q}:", " ".join(f"s={s}:{score(q, s, 'first')}" for s in (0, 12, 14, 16, 18, 20)))
