"""For the edges a straight x can't meet: x = X0 + row * s + (row odd ? delta : 0), s and delta
whole numbers of 1/2^17 of a pixel. Prints the (s, delta) that some X0 meets every row with."""
import pickle, sys, collections
from fractions import Fraction as F
name = sys.argv[1]
rows = pickle.load(open(f"build/aa1/{name}-rows.pkl", "rb"))
edges = collections.OrderedDict()
for r in rows: edges.setdefault((r[0], r[1]), []).append(r)
U = 2**17
for (frame, band), v in edges.items():
    a, b = v[0][9], v[0][10]
    if b[0] == a[0]: continue
    g = ((min(a[0], b[0]) // 16) + 1) & ~1
    S = F(b[0] - a[0], b[1] - a[1]); centre = round(S * U)
    con = []
    for frame_, band_, y, px, d, p, e, inner, outer, a_, b_ in v:
        A = 4096 * (px + 1) - 2 * ((px - g) % 4) - 32 * p
        con.append((y, (A - 31) * 32, (A + 1) * 32))      # lo <= x < hi, in 1/2^17
    good = []
    for s in range(centre - 2, centre + 3):
        for delta in range(-48, 49):
            lo = max(l - y * s - (delta if y & 1 else 0) for y, l, h in con)
            hi = min(h - y * s - (delta if y & 1 else 0) for y, l, h in con)
            if lo < hi: good.append((s, delta))
    by = collections.defaultdict(list)
    for s, delta in good: by[s].append(delta)
    print(f"f{frame} b{band} dx={b[0]-a[0]:+d} dy={b[1]-a[1]} ya={a[1]:3} S={float(S*U):8.3f}:", {s: (min(d), max(d)) for s, d in by.items()} or "none")
