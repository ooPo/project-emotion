"""Where is the stepper exact? With rows in pairs and the odd row's offset rounded away from 0,
each edge's E0 is bounded; this prints how far the even rows' line E0 + row * s lies below the
vertex at each end, in 1/2^17 of a pixel: at a (the upper) and at b (the lower)."""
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
    if a[0] == b[0]: continue
    g = ((min(a[0], b[0]) // 16) + 1) & ~1
    S = F(b[0] - a[0], b[1] - a[1]); s = rnd(S * U)
    D = (-(-abs(s) // 64) * 64) * (1 if s >= 0 else -1)
    lo, hi = -10**12, 10**12
    for frame_, band_, y, px, d, p, e, inner, outer, a_, b_ in v:
        A = 2048 * (px + 1) - (px - g) % 4 - 16 * p
        base = (y >> 1) * 2 * s + (y & 1) * D
        lo = max(lo, (A - 15) * 64 - base); hi = min(hi, (A + 1) * 64 - base)
    if lo >= hi: print(f"f{frame} b{band} s={s}: not met"); continue
    at = lambda vertex: (F(vertex[0], 16) * U - (F(lo + hi, 2) + F(vertex[1], 16) * s))
    out.append((a, b, s, lo, hi))
    print(f"f{frame} b{band} a=({a[0]//16}+{a[0]%16:2}/16,{a[1]:3}) b.x={b[0]//16}+{b[0]%16:2}/16 s={s:6} width {hi-lo:3}: below a by {float(at(a)):7.1f}, below b by {float(at(b)):7.1f}")
pickle.dump(out, open(f"build/aa1/{name}-anchor.pkl", "wb"))
