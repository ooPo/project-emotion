"""rule3.py's rule for right edges, over what a mirror image leaves open: the offset inward,
where the groups of four start (j: the group origin is (greatest column + j) & ~1), which
column of a group the count runs from, and its sign. Best few printed."""
import pickle, sys, collections, math, itertools
from fractions import Fraction as F
U = 2**17
def rnd(x): return int(x + F(1, 2)) if x >= 0 else -int(-x + F(1, 2))
name = sys.argv[1]
rows = pickle.load(open(f"build/aa1/{name}-rows.pkl", "rb"))
pre = []; cache = {}
for frame, band, y, px, d, p, e, inner, outer, a, b in rows:
    if (a, b) not in cache:
        dy = b[1] - a[1]; s = rnd(F(b[0] - a[0], dy) * U)
        D = (-(-abs(s) // 64) * 64) * (1 if s >= 0 else -1)
        o = max(a, b)
        cache[(a, b)] = (s, D, o[0] // 16, F(o[0], 16) * U - F(o[1], 16) * s, 0 if dy & (dy - 1) == 0 else 1, o is a)
    s, D, maxcol, x0, t, even_on = cache[(a, b)]
    x = x0 + 2 * (y >> 1) * s + (y & 1) * D if even_on else x0 + (2 * (y >> 1) + 1) * s - (1 - (y & 1)) * D
    pre.append((x, px, p, maxcol, t))
res = []
for add in range(-96, 33, 1 if len(sys.argv) > 2 else 8):
    Xs = [math.floor((x + add) / 64) - 2048 * (px - 1) for x, px, p, maxcol, t in pre]
    for j, first, sign in itertools.product(range(4), (-3, -2, -1, 0), (1, -1)):
        if len(sys.argv) > 2 and (j, first, sign) != tuple(int(v) for v in sys.argv[2:5]): continue
        ok = 0
        for X, (x, px, p, maxcol, t) in zip(Xs, pre):
            g = (maxcol + j) & ~1
            ok += ((X + sign * t * ((px - g) % 4 + first)) >> 4) == p
        res.append((ok, add, j, first, sign))
for r in sorted(res, reverse=True)[:12]: print(r, "of", len(pre))
