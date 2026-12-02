"""Each edge's window for its stepping's x, less the line of slope s through its outermost
vertex (columns counted from a group's third), beside what might move it: s, s's rounding
error, the vertex's y and its fraction."""
import pickle, sys, collections, math
from fractions import Fraction as F
U = 2**17
def rnd(x): return int(x + F(1, 2)) if x >= 0 else -int(-x + F(1, 2))
for name in sys.argv[1:2]:
    rows = pickle.load(open(f"build/aa1/{name}-rows.pkl", "rb")); left = "left" in name
    edges = collections.OrderedDict(); out = []; unmet = 0
    for r in rows: edges.setdefault((r[0], r[1]), []).append(r)
    for (frame, band), v in edges.items():
        a, b = v[0][9], v[0][10]
        dy = b[1] - a[1]; S = F(b[0] - a[0], dy) * U; s = rnd(S); t = 0 if dy & (dy - 1) == 0 else 1
        g = (((min(a[0], b[0]) // 16) + 1) & ~1) if left else (((max(a[0], b[0]) // 16) + 2) & ~1)
        D = (-(-abs(s) // 64) * 64) * (1 if s >= 0 else -1)
        lo, hi = -10**12, 10**12
        for frame_, band_, y, px, d, p, e, inner, outer, a_, b_ in v:
            k = t * ((px - g) % 4 - 2)
            base = (y >> 1) * 2 * s + (y & 1) * D
            if left: A = 2048 * (px + 1) - k - 16 * p; l, h = (A - 15) * 64 - base, (A + 1) * 64 - base
            else: A = 16 * p + 2048 * (px - 1) - k; l, h = A * 64 - base, (A + 16) * 64 - base
            lo, hi = max(lo, l), min(hi, h)
        if lo >= hi: unmet += 1; continue
        o = (min(a, b) if left else max(a, b)) if len(sys.argv) < 3 or sys.argv[2] != "top" else a
        x0 = F(o[0], 16) * U - F(o[1], 16) * s
        # the stepping's x floors to a unit: the window is of floor(x / 64) * 64
        out.append((s, float(lo - x0), float(hi - x0), float(S - s), o[1], o[1] % 16, o is a, float((S - s) * dy / 16)))
    print(name, "unmet", unmet)
    for o in sorted(out): print(f"   s={o[0]:6} window ({o[1]:7.1f},{o[2]:7.1f}]  s error {o[3]:+.3f}  outer y {o[4]:5} frac {o[5]:2} top {o[6]}  error over the edge {o[7]:+7.1f}")
