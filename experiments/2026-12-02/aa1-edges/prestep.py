"""Is the start a vertex's x (a whole number of 1/2^11) plus a rounded step to a row? For each
exact-slope edge, the window its stepping's x at row 0 must lie in (columns counted from a
group's third); then for each anchor vertex, row stepped to, rounding of the step and unit
added, how many edges' windows hold the x that rule gives.

usage: prestep.py <names...>"""
import pickle, sys, collections, math, itertools
from fractions import Fraction as F
U = 2**17; E = []
for name in sys.argv[1:]:
    rows = pickle.load(open(f"build/aa1/{name}-rows.pkl", "rb")); left = "left" in name
    edges = collections.OrderedDict()
    for r in rows: edges.setdefault((r[0], r[1]), []).append(r)
    for (frame, band), v in edges.items():
        a, b = v[0][9], v[0][10]
        dy = b[1] - a[1]; S = F(b[0] - a[0], dy) * U
        if S.denominator != 1: continue
        s = int(S); t = 0 if dy & (dy - 1) == 0 else 1
        g = (((min(a[0], b[0]) // 16) + 1) & ~1) if left else (((max(a[0], b[0]) // 16) + 2) & ~1)
        D = (-(-abs(s) // 64) * 64) * (1 if s >= 0 else -1)
        lo, hi = -10**12, 10**12
        for frame_, band_, y, px, d, p, e, inner, outer, a_, b_ in v:
            k = t * ((px - g) % 4 - 2)
            base = (y >> 1) * 2 * s + (y & 1) * D
            if left: A = 2048 * (px + 1) - k - 16 * p; l, h = (A - 15) * 64 - base, (A + 1) * 64 - base
            else: A = 16 * p + 2048 * (px - 1) - k; l, h = A * 64 - base, (A + 16) * 64 - base
            lo, hi = max(lo, l), min(hi, h)
        if lo < hi: E.append((a, b, s, D, lo, hi, left))
print(len(E), "edges")
ROUND = {"up": lambda x: -((-x) // 64) * 64, "down": lambda x: (x // 64) * 64, "near": lambda x: ((x + 32) // 64) * 64,
         "away": lambda x: (-((-abs(x)) // 64) * 64) * (1 if x >= 0 else -1), "toward": lambda x: (abs(x) // 64 * 64) * (1 if x >= 0 else -1), "none": lambda x: x}
ANCHOR = {"top": lambda a, b, left: a, "bottom": lambda a, b, left: b, "outer": lambda a, b, left: (min(a, b) if left else max(a, b)),
          "inner": lambda a, b, left: (max(a, b) if left else min(a, b))}
ROW = {"next": lambda y: -((-y) // 16), "floor": lambda y: y // 16, "even below": lambda y: (-((-y) // 32)) * 2, "even above": lambda y: (y // 32) * 2, "near": lambda y: (y + 8) // 16}
res = []
for an, ro, rd, add in itertools.product(ANCHOR, ROW, ROUND, (0, 32, 64, 96, 128)):
    ok = 0
    for a, b, s, D, lo, hi, left in E:
        v = ANCHOR[an](a, b, left); row = ROW[ro](v[1])
        step = F((row * 16 - v[1]) * s, 16)
        x = v[0] * U // 16 + ROUND[rd](step)        # the stepping's x at that row
        # carried to row 0 as the rows go: pairs
        x0 = x - ((row >> 1) * 2 * s + (row & 1) * D)
        # coverage floors x to a unit; the window is on that floor
        ok += lo <= (math.floor(x0 / 64) * 64 + add) < hi if rd != "none" else lo <= x0 + add < hi
    res.append((ok, an, ro, rd, add))
for r in sorted(res, reverse=True)[:14]: print(r)
