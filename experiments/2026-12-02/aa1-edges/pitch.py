"""How much short of a pixel is a column inside a group of four? For each edge, the range of t
(in 1/2^11 of a pixel a column, tried in sixteenths) for which coverage = (2048 (px + 1) -
floor(k t) - floor(x / 64)) >> 4 meets every row with some start; rows in pairs as measured.
Printed beside the edge's height in sixteenths, to find what t comes from."""
import pickle, sys, collections
from fractions import Fraction as F
name = sys.argv[1]
rows = pickle.load(open(f"build/aa1/{name}-rows.pkl", "rb"))
edges = collections.OrderedDict()
for r in rows: edges.setdefault((r[0], r[1]), []).append(r)
U = 2**17
def rnd(x): return int(x + F(1, 2)) if x >= 0 else -int(-x + F(1, 2))
out = []
for (frame, band), v in edges.items():
    a, b = v[0][9], v[0][10]
    g = ((min(a[0], b[0]) // 16) + 1) & ~1
    S = F(b[0] - a[0], b[1] - a[1]); s = rnd(S * U)
    D = (-(-abs(s) // 64) * 64) * (1 if s >= 0 else -1) if s % 32 else s
    good = []; best = (0, None)
    for t16 in range(0, 41):
        ev = []
        for frame_, band_, y, px, d, p, e, inner, outer, a_, b_ in v:
            k = ((px - g) % 4) * t16 * 4        # in 1/2^17
            base = (y >> 1) * 2 * s + (y & 1) * D
            A = 2048 * (px + 1) - 16 * p
            ev.append(((A - 15) * 64 - base - k, 1)); ev.append(((A + 1) * 64 - base - k, -1))
        ev.sort(key=lambda z: (z[0], z[1])); count = top = 0
        for value, step in ev:
            count += step; top = max(top, count)
        if top == len(v): good.append(t16 / 16)
        if top > best[0]: best = (top, t16 / 16)
    dy = b[1] - a[1]
    out.append((dy, b[0] - a[0], good, best))
    print(f"f{frame} b{band} dy={dy} dx={b[0]-a[0]:+5} k seen {sorted({(r[3]-g)%4 for r in v})}: t in", (good[0], good[-1]) if good else f"none (best {best[1]} meets {best[0]} of {len(v)})")
pickle.dump(out, open(f"build/aa1/{name}-pitch.pkl", "wb"))
