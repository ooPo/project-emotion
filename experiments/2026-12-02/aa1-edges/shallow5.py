"""Shallow edges whose outermost vertex is the right one: do their groups of four columns start
from that vertex's column instead of the left one's? Scores, for each way of taking the group
origin from the right vertex's column (c, go: ((column + c) & ~1) + go), each j0.

usage: shallow5.py <name>"""
import pickle, sys, collections, math, itertools
from fractions import Fraction as F
U = 2**17
def rnd(x): return int(x + F(1, 2)) if x >= 0 else -int(-x + F(1, 2))
name = sys.argv[1]; top = "left" in name
rows = pickle.load(open(f"build/aa1/{name}-rows.pkl", "rb"))
pre = []; cache = {}
for frame, band, x, py, d, p, e, inner, outer, a, b in rows:
    if (a, b) not in cache:
        dx = b[1] - a[1]; s = rnd(F(b[0] - a[0], dx) * U)
        D = (-(-abs(s) // 64) * 64) * (1 if s >= 0 else -1)
        o = min(a, b) if top else max(a, b)
        cache[(a, b)] = (s, D, F(o[0], 16) * U - F(o[1], 16) * s, a[1] // 16, b[1] // 16, o is b)
    if cache[(a, b)][5]: pre.append((x, py, p) + cache[(a, b)])
res = []
for which, c, go, j0 in itertools.product((3, 4), range(2), (0, 2), range(4)):
    ok = 0
    for x, py, p, s, D, y0, acol, bcol, _ in pre:
        g = (((acol, bcol)[which - 3] + c) & ~1) + go
        j = (x - g) % 4
        y = y0 + (x - j + j0) * s + (j - j0) * D
        yy = math.floor((y + (64 if top else 0)) / 64)
        ok += ((((2048 * (py + 1) - (py & 1) - yy) >> 4) if top else ((yy - 2048 * (py - 1) - (1 - (py & 1))) >> 4)) == p)
    res.append((ok, "left" if which == 3 else "right", c, go, j0))
print(len(pre), "pixels")
for r in sorted(res, reverse=True)[:6]: print("  ", r)
