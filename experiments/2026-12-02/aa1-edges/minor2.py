"""minor.py's plain stepper with the edge's x cut to a coarser unit before coverage is taken:
x(row) = start + row * s, X = x rounded inward to a whole Q (in 1/2^17 of a pixel), coverage
(2^17 (px + 1) - X) >> 10 for a left edge. How many edges some start meets whole, by Q and by
how the rows step (singly, or in pairs with the odd row's offset rounded to Q or to 64).
usage: minor2.py <name>"""
import sys, pickle, collections
from fractions import Fraction as F
name = sys.argv[1]; left = "left" in name; U = 1 << 17
rows = pickle.load(open(f"build/aa1/{name}-rows.pkl", "rb"))
by = collections.OrderedDict()
for r in rows: by.setdefault((r[0], r[1]), []).append(r)
def rnd(x): return int(x + F(1, 2)) if x >= 0 else -int(-x + F(1, 2))
def away(s, q): return (-(-abs(s) // q) * q) * (1 if s >= 0 else -1)
def met(v, s, Q, step):
    lo, hi = -10**12, 10**12; count = collections.Counter()
    ev = []
    for frame, band, y, px, d, p, e, inner, outer, a, b in v:
        base = step(y, s)
        if left:
            L, H = 64 * (2048 * (px + 1) - 16 * p - 15), 64 * (2048 * (px + 1) - 16 * p)
            l, h = Q * (-(-L // Q) - 1) + 1 - base, Q * (H // Q) - base      # x in (.., ..], whole u
        else:
            L, H = 64 * (16 * p + 2048 * (px - 1)), 64 * (16 * p + 2048 * (px - 1) + 15)
            l, h = Q * (-(-L // Q)) - base, Q * (H // Q) + Q - 1 - base
        ev.append((l, 0)); ev.append((h, 1))
    ev.sort(); c = top = 0
    for value, kind in ev:
        if kind == 0: c += 1; top = max(top, c)
        else: c -= 1
    return top
STEPS = {"single": lambda Q: (lambda y, s: y * s), "pairs away Q": lambda Q: (lambda y, s: (y >> 1) * 2 * s + (y & 1) * away(s, Q)),
         "pairs away 64": lambda Q: (lambda y, s: (y >> 1) * 2 * s + (y & 1) * away(s, 64)),
         "fours": lambda Q: (lambda y, s: (y >> 2) * 4 * s + (y & 3) * away(s, 64))}
total = sum(len(v) for v in by.values())
for Q in (16, 32, 64, 128, 256, 512):
    for nm, mk in STEPS.items():
        whole = pixels = 0
        for key, v in by.items():
            a, b = v[0][9], v[0][10]; s = rnd(F(b[0] - a[0], b[1] - a[1]) * U)
            t = met(v, s, Q, mk(Q)); whole += t == len(v); pixels += t
        print(f"Q={Q:3} {nm:14} edges met whole {whole:2} of {len(by)}; pixels with the best start {pixels} of {total}")
