"""shallow3.py's best choice, split by which way the edge leans and swept finer: the column of
a group on the line (j0), the offset inward, and the odd (or even) row's shortfall.

usage: shallow4.py <name>"""
import pickle, sys, collections, math, itertools
from fractions import Fraction as F
U = 2**17
def rnd(x): return int(x + F(1, 2)) if x >= 0 else -int(-x + F(1, 2))
name = sys.argv[1]; top = "left" in name
rows = pickle.load(open(f"build/aa1/{name}-rows.pkl", "rb"))
pre = collections.defaultdict(list); cache = {}
for frame, band, x, py, d, p, e, inner, outer, a, b in rows:
    if (a, b) not in cache:
        dx = b[1] - a[1]; s = rnd(F(b[0] - a[0], dx) * U)
        D = (-(-abs(s) // 64) * 64) * (1 if s >= 0 else -1)
        o = min(a, b) if top else max(a, b)
        cache[(a, b)] = (s, D, F(o[0], 16) * U - F(o[1], 16) * s, ((a[1] // 16) + 1) & ~1)
    pre[cache[(a, b)][0] >= 0].append((x, py, p) + cache[(a, b)])
for lean, rws in pre.items():
    res = []
    for go, j0 in itertools.product((0, 2), range(4)):
        ys = []
        for x, py, p, s, D, y0, g in rws:
            j = (x - g - go) % 4
            ys.append(y0 + (x - j + j0) * s + (j - j0) * D)
        for add in range(0, 137, 8):
            Y = [math.floor((y + (add if top else -add)) / 64) for y in ys]
            for r, par in ((0, 0), (1, 1), (1, 0), (-1, 1), (-1, 0)):
                ok = sum(((((2048 * (py + 1) - r * ((py & 1) == par) - yy) >> 4) if top else ((yy - 2048 * (py - 1) + r * ((py & 1) == par)) >> 4)) == p)
                         for yy, (x, py, p, s, D, y0, g) in zip(Y, rws))
                res.append((ok, go, j0, add, r, par))
    print("slope at least 0:" if lean else "slope under 0:", len(rws), "pixels")
    for r in sorted(res, reverse=True)[:6]: print("  ", r)
