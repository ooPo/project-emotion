"""Even rows and odd rows as two steppers of twice the slope, each from a start of its own:
x(row) = start[row & 1] + (row >> 1) * 2s, s the slope rounded to 1/2^17 of a pixel. Prints
where each start must be, as how far below the exact x of row 0 or 1 it is, in 1/2^17."""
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
    lo = [-10**12, -10**12]; hi = [10**12, 10**12]
    for frame_, band_, y, px, d, p, e, inner, outer, a_, b_ in v:
        A = 4096 * (px + 1) - 2 * ((px - g) % 4) - 32 * p
        l, h = (A - 31) * 32 - (y >> 1) * 2 * s, (A + 1) * 32 - (y >> 1) * 2 * s
        lo[y & 1] = max(lo[y & 1], l); hi[y & 1] = min(hi[y & 1], h)
    exact = [(F(a[0]) + (16 * r - a[1]) * S) / 16 * U for r in (0, 1)]
    ok = lo[0] < hi[0] and lo[1] < hi[1]
    out.append(((frame, band), a, b, s, lo, hi, exact))
    print(f"f{frame} b{band} x={a[0]//16}+{a[0]%16:2}/16 ya={a[1]:3} dx={b[0]-a[0]:+5} s={s:6}: even start below exact by ({float(exact[0]-hi[0]):7.1f},{float(exact[0]-lo[0]):7.1f}]  odd by ({float(exact[1]-hi[1]):7.1f},{float(exact[1]-lo[1]):7.1f}]" + ("" if ok else "  NONE"))
pickle.dump(out, open(f"build/aa1/{name}-starts.pkl", "wb"))
