"""Minor edges with the reference row of a pair the one nearer the triangle's middle vertex
(even on the lower edge, odd on the upper) and the other row's offset rounded inward to 64:
edges met whole with the best start, by how the slope is rounded, with and without a column
shortfall counted from each column of a group.  usage: minor4.py <name>"""
import sys, pickle, collections, math
from fractions import Fraction as F
name = sys.argv[1]; left = "left" in name; U = 1 << 17
rows = pickle.load(open(f"build/aa1/{name}-rows.pkl", "rb"))
kind, side, edges, _, _ = pickle.load(open(f"build/aa1/{name}.pkl", "rb"))
third = {(f, b): t for f, b, a_, b_, t in edges}
by = collections.OrderedDict()
for r in rows: by.setdefault((r[0], r[1]), []).append(r)
def rnd(x): return int(x + F(1, 2)) if x >= 0 else -int(-x + F(1, 2))
SLOPES = {"nearest": rnd, "toward 0": lambda S: int(abs(S)) * (1 if S >= 0 else -1), "away": lambda S: math.ceil(abs(S)) * (1 if S >= 0 else -1),
          "down": lambda S: math.floor(S), "up": lambda S: math.ceil(S)}
def inward64(s):      # s rounded to a whole 64 toward the inside: right for a left edge
    return -((-s) // 64) * 64 if left else (s // 64) * 64
def best(v, step, kf):
    ev = []
    for frame, band, y, px, d, p, e, inner, outer, a, b in v:
        base = step(y); k = kf(px)
        if left: A = 2048 * (px + 1) - 16 * p - k; l, h = (A - 16) * 64 + 1 - base, A * 64 - base
        else: A = 16 * p + 2048 * (px - 1) + k; l, h = A * 64 - base, (A + 16) * 64 - 1 - base
        ev.append((l, 0)); ev.append((h, 1))
    ev.sort(); c = top = 0
    for value, kind in ev:
        if kind == 0: c += 1; top = max(top, c)
        else: c -= 1
    return top
res = collections.Counter(); pix = collections.Counter()
for key, v in by.items():
    a, b = v[0][9], v[0][10]; S = F(b[0] - a[0], b[1] - a[1]) * U; t = third[key]
    upper = t[1] > b[1]                      # the edge is the triangle's upper minor one
    for nm, f in SLOPES.items():
        s = f(S)
        if upper: step = lambda y: ((y >> 1) * 2 + 1) * s - (1 - (y & 1)) * (-inward64(-s))   # the odd row on the line; even = odd - s rounded inward
        else: step = lambda y: (y >> 1) * 2 * s + (y & 1) * inward64(s)
        for kn, kf in (("no shortfall", lambda px: 0),) + tuple((f"shortfall from {g}", (lambda g: lambda px: (px - g) % 4)(g)) for g in range(4)):
            got = best(v, step, kf); res[(nm, kn)] += got == len(v); pix[(nm, kn)] += got
n = sum(len(v) for v in by.values())
for k, c in sorted(res.items(), key=lambda z: -pix[z[0]])[:10]: print(f"   slope {k[0]:9} {k[1]:18} edges whole {c:2} of {len(by)}; pixels {pix[k]} of {n}")
