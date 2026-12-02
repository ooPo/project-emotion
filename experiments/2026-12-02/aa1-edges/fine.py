"""Is the slope finer than 1/2^17? Anchors the even rows' line at the upper vertex, `below` of
1/2^17 under it, and looks for the slopes in 1/2^21 of a pixel a row that meet every row of an
edge (rows in pairs, the odd row's offset the 1/2^17 slope rounded away from 0 to 64). Prints
the range beside the exact slope."""
import pickle, sys, collections
from fractions import Fraction as F
name = sys.argv[1]; below = int(sys.argv[2]) if len(sys.argv) > 2 else 64
rows = pickle.load(open(f"build/aa1/{name}-rows.pkl", "rb"))
edges = collections.OrderedDict()
for r in rows: edges.setdefault((r[0], r[1]), []).append(r)
U = 2**17
def rnd(x): return int(x + F(1, 2)) if x >= 0 else -int(-x + F(1, 2))
for (frame, band), v in edges.items():
    a, b = v[0][9], v[0][10]
    if a[0] == b[0]: continue
    g = ((min(a[0], b[0]) // 16) + 1) & ~1
    S = F(b[0] - a[0], b[1] - a[1]); s = rnd(S * U)
    D = (-(-abs(s) // 64) * 64) * (1 if s >= 0 else -1)
    good = []
    centre = round(S * U * 16)
    for s21 in range(centre - 12, centre + 13):
        fine = F(s21, 16)
        ok = True
        for frame_, band_, y, px, d, p, e, inner, outer, a_, b_ in v:
            x = F(a[0], 16) * U - below + (2 * (y >> 1) - F(a[1], 16)) * fine + (y & 1) * D
            if (2048 * (px + 1) - (px - g) % 4 - (x // 64)) >> 4 != p: ok = False; break
        if ok: good.append(s21)
    print(f"f{frame} b{band} s={s:6} exact*16={float(S*U*16):11.2f} meets with slope*16 in", (good[0], good[-1]) if good else "none", f"  (from exact: {good[0]-float(S*U*16):+.2f} .. {good[-1]-float(S*U*16):+.2f})" if good else "")
