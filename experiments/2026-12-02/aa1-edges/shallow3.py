"""A shallow edge by the steep edge's rule in blocks, nothing fitted: the line of slope s (dy/dx
to the nearest 1/2^17) through the vertex furthest out (the least y of a top edge), moved `add`
inward; columns in groups of four from origin o (modulo 4), one column of a group (j0) on the
line and the others |D| a column further inward of it or outward, D being s rounded away from
0 to 64; and a row of each pair `r` units of 1/2^11 short. Scores every choice; best printed.

usage: shallow3.py <name>"""
import pickle, sys, collections, math, itertools
from fractions import Fraction as F
U = 2**17
def rnd(x): return int(x + F(1, 2)) if x >= 0 else -int(-x + F(1, 2))
name = sys.argv[1]; top = "left" in name
rows = pickle.load(open(f"build/aa1/{name}-rows.pkl", "rb"))
pre = []; cache = {}
for frame, band, x, py, d, p, e, inner, outer, a, b in rows:      # a, b are (y, x)
    if (a, b) not in cache:
        dx = b[1] - a[1]; s = rnd(F(b[0] - a[0], dx) * U)
        D = (-(-abs(s) // 64) * 64) * (1 if s >= 0 else -1)
        o = min(a, b) if top else max(a, b)
        cache[(a, b)] = (s, D, F(o[0], 16) * U - F(o[1], 16) * s, o is a, a[1] // 16)
    pre.append((x, py, p) + cache[(a, b)])
res = []
for o, j0, mode in itertools.product(range(4), range(4), ("abs", "min")):
    ys = []
    for x, py, p, s, D, y0, first, mincol in pre:
        g = o if mode == "abs" else ((mincol + 1) & ~1) + o
        j = (x - g) % 4; base = x - j
        ys.append(y0 + (base + j0) * s + (j - j0) * D)
    for add in range(-64, 129, 16):
        Y = [math.floor((y + (add if top else -add)) / 64) for y in ys]
        for r, par in itertools.product((-2, -1, 0, 1, 2), (0, 1)):
            if r == 0 and par: continue
            ok = 0
            for yy, (x, py, p, s, D, y0, first, mincol) in zip(Y, pre):
                k = r * ((py & 1) == par)
                ok += (((2048 * (py + 1) - k - yy) >> 4) if top else ((yy - 2048 * (py - 1) + k) >> 4)) == p
            res.append((ok, o, j0, mode, add, r, par))
print("emulator now", sum(r[5] == r[6] for r in rows), "of", len(rows))
for r in sorted(res, reverse=True)[:12]: print(r)
