"""One stepper, and eleven bits: x(row) = X0 + row * s in 1/2^17 of a pixel, s the slope rounded
to nearest; coverage = (2048 (px + 1) - k - floor(x / 64)) >> 4, k the fringe column's place in
its group of four. Prints the X0 that meets every row of each edge, as how far below the exact
x of row 0 it is."""
import pickle, sys, collections
from fractions import Fraction as F
name = sys.argv[1]; quiet = len(sys.argv) > 2
rows = pickle.load(open(f"build/aa1/{name}-rows.pkl", "rb"))
left = "left" in name
edges = collections.OrderedDict()
for r in rows: edges.setdefault((r[0], r[1]), []).append(r)
U = 2**17
def rnd(x): return int(x + F(1, 2)) if x >= 0 else -int(-x + F(1, 2))
met = 0; out = []
for (frame, band), v in edges.items():
    a, b = v[0][9], v[0][10]
    g = ((min(a[0], b[0]) // 16) + 1) & ~1
    S = F(b[0] - a[0], b[1] - a[1]); s = rnd(S * U)
    lo, hi = -10**12, 10**12
    for frame_, band_, y, px, d, p, e, inner, outer, a_, b_ in v:
        # 16 p <= 2048 (px+1) - k - f < 16 (p+1), f = floor(x / 64)  =>  f in [A - 15, A], A = 2048 (px+1) - k - 16 p
        A = 2048 * (px + 1) - (px - g) % 4 - 16 * p
        lo = max(lo, (A - 15) * 64 - y * s); hi = min(hi, (A + 1) * 64 - y * s)   # lo <= X0 < hi
    exact = (F(a[0]) + (0 - a[1]) * S) / 16 * U
    met += lo < hi; out.append((a, b, s, lo, hi))
    if not quiet or lo >= hi:
        print(f"f{frame} b{band} x={a[0]//16}+{a[0]%16:2}/16 ya={a[1]:3} dx={b[0]-a[0]:+5} dy={b[1]-a[1]} s={s:6}: X0 below exact by ({float(exact-hi):7.1f},{float(exact-lo):7.1f}]" + ("" if lo < hi else "  NONE"))
print(met, "of", len(edges), "edges met in every row")
pickle.dump(out, open(f"build/aa1/{name}-x0.pkl", "wb"))
