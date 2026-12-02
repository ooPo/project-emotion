"""Where each edge's stepping must start, by the rules so far: the slope s to 1/2^17, rows in
pairs (the odd row's offset s rounded away from 0 to 64), eleven-bit coverage, and a column
inside a group of four one unit short of a pixel unless the edge's height is a power of two.
Prints how far below each vertex the even rows' line passes, in 1/2^17 of a pixel."""
import pickle, sys, collections
from fractions import Fraction as F
name = sys.argv[1]
rows = pickle.load(open(f"build/aa1/{name}-rows.pkl", "rb"))
left = "left" in name
edges = collections.OrderedDict()
for r in rows: edges.setdefault((r[0], r[1]), []).append(r)
U = 2**17
def rnd(x): return int(x + F(1, 2)) if x >= 0 else -int(-x + F(1, 2))
met = 0; out = []
for (frame, band), v in edges.items():
    a, b = v[0][9], v[0][10]
    dy = b[1] - a[1]; t = 0 if dy & (dy - 1) == 0 else 1
    g = (((min(a[0], b[0]) // 16) + 1) & ~1) if left else (((max(a[0], b[0]) // 16) + 2) & ~1)
    S = F(b[0] - a[0], dy); s = rnd(S * U)
    D = (-(-abs(s) // 64) * 64) * (1 if s >= 0 else -1)
    lo, hi = -10**12, 10**12
    for frame_, band_, y, px, d, p, e, inner, outer, a_, b_ in v:
        k = t * ((px - g) % 4)
        base = (y >> 1) * 2 * s + (y & 1) * D
        if left: A = 2048 * (px + 1) - k - 16 * p; l, h = (A - 15) * 64 - base, (A + 1) * 64 - base
        else: A = 16 * p + 2048 * (px - 1) - k; l, h = A * 64 - base, (A + 16) * 64 - base
        lo, hi = max(lo, l), min(hi, h)
    if lo >= hi:
        print(f"f{frame} b{band} s={s:6} dy={dy}: not met"); continue
    met += 1
    at = lambda vertex, e0: float(F(vertex[0], 16) * U - (e0 + F(vertex[1], 16) * s))
    out.append((a, b, s, lo, hi))
    print(f"f{frame} b{band} a=({a[0]//16}+{a[0]%16:2}/16,{a[1]:3}) dx={b[0]-a[0]:+5} dy={dy} s={s:6}: below a by ({at(a, hi):7.1f},{at(a, lo):7.1f}]  below b by ({at(b, hi):7.1f},{at(b, lo):7.1f}]")
print(met, "of", len(edges), "edges met")
pickle.dump(out, open(f"build/aa1/{name}-starts2.pkl", "wb"))
