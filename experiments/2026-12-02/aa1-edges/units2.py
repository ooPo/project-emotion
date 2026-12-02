"""As units.py with columns counted from a group's third, for every exact-slope edge of the
sets given whose start is pinned to one unit: one line an edge, with what might decide whether
the console's x is one unit or two over the true x's floor."""
import pickle, sys, collections, math
from fractions import Fraction as F
U = 2**17; out = []
for name in sys.argv[1:]:
    rows = pickle.load(open(f"build/aa1/{name}-rows.pkl", "rb")); left = "left" in name
    edges = collections.OrderedDict()
    for r in rows: edges.setdefault((r[0], r[1]), []).append(r)
    for (frame, band), v in edges.items():
        a, b = v[0][9], v[0][10]
        dy = b[1] - a[1]; S = F(b[0] - a[0], dy) * U
        if S.denominator != 1: continue
        s = int(S); t = 0 if dy & (dy - 1) == 0 else 1
        mincol = min(a[0], b[0]) // 16
        g = ((mincol + 1) & ~1) if left else (((max(a[0], b[0]) // 16) + 2) & ~1)
        D = (-(-abs(s) // 64) * 64) * (1 if s >= 0 else -1)
        lo, hi = -10**12, 10**12
        for frame_, band_, y, px, d, p, e, inner, outer, a_, b_ in v:
            k = t * ((px - g) % 4 - 2)
            base = (y >> 1) * 2 * s + (y & 1) * D
            if left: A = 2048 * (px + 1) - k - 16 * p; l, h = (A - 15) * 64 - base, (A + 1) * 64 - base
            else: A = 16 * p + 2048 * (px - 1) - k; l, h = A * 64 - base, (A + 16) * 64 - base
            lo, hi = max(lo, l), min(hi, h)
        if hi - lo != 64: continue
        x0 = F(a[0], 16) * U - F(a[1], 16) * s
        n = math.floor(F(lo, 64)) - math.floor(x0 / 64)
        low = min(a, b); firstrow = -((-a[1]) // 16)
        xlow_at = F(low[0], 16) * U
        out.append((n, dy, s, int(x0 % 64), a[1] % 16, a[0] % 16, b[0] % 16, firstrow & 1, mincol & 1, (g // 2) & 1, s % 64, int(x0 // 64) % 16, int(x0//64) % 2))
print("n dy s xpart yafrac xafrac xbfrac firstodd mincolodd g/2odd s%64 unit%16 unitodd")
for o in sorted(out): print(*o)
