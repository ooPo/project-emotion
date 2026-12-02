"""With the slope rounded to the nearest 1/2^17 of a pixel a row, the x each edge must have
started from: coverage = floor(128 * (px + 1 - x) - k / 16), x = X0 + row * slope. Prints the
range of X0 (x at row 0) every row allows, as its distance below the exact x there, in 1/4096
of a pixel, with the edge."""
import pickle, sys, collections
from fractions import Fraction as F
name = sys.argv[1]; BITS = int(sys.argv[2]) if len(sys.argv) > 2 else 17
rows = pickle.load(open(f"build/aa1/{name}-rows.pkl", "rb"))
edges = collections.OrderedDict()
for r in rows: edges.setdefault((r[0], r[1]), []).append(r)
full = 0
for (frame, band), v in edges.items():
    a, b = v[0][9], v[0][10]
    g = ((min(a[0], b[0]) // 16) + 1) & ~1
    S = F(b[0] - a[0], b[1] - a[1])
    Sq = F(round(S * 2**BITS), 2**BITS)
    lo, hi = F(-10**9), F(10**9)
    for frame_, band_, y, px, d, p, e, inner, outer, a_, b_ in v:
        # p <= 128 (px + 1 - x) - k/16 < p + 1, x = X0 + y Sq
        k = F((px - g) % 4, 16)
        top = px + 1 - (p + k) / 128 - y * Sq          # X0 <= top
        bottom = px + 1 - (p + 1 + k) / 128 - y * Sq   # X0 > bottom
        lo, hi = max(lo, bottom), min(hi, top)
    exact0 = (F(a[0]) + (0 - a[1]) * S) / 16
    full += lo < hi
    print(f"f{frame} b{band} x={a[0]//16}+{a[0]%16:2}/16 ya={a[1]:3} dx={b[0]-a[0]:+5} dy={b[1]-a[1]} S*2^{BITS}={float(S*2**BITS):9.3f}: exact - X0 in ({float((exact0-hi)*4096):+7.3f}, {float((exact0-lo)*4096):+7.3f}] /4096" + ("" if lo < hi else "  NO X0"))
print(full, "of", len(edges), "edges have an X0 that meets every row")
