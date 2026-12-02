"""Tries the steep edges' structure on any rows file, each piece on or off: the minor coordinate
stepped in pairs (the odd step's offset the slope rounded away from 0 to 64) or one at a time,
and the group-of-four offset with either sign or none, its origin modulo 4 the best for each
edge. The start is the best for each edge. Counts the fringe pixels met."""
import pickle, sys, collections
from fractions import Fraction as F
name = sys.argv[1]
rows = pickle.load(open(f"build/aa1/{name}-rows.pkl", "rb"))
left = "left" in name
edges = collections.OrderedDict()
for r in rows: edges.setdefault((r[0], r[1]), []).append(r)
U = 2**17
def rnd(x): return int(x + F(1, 2)) if x >= 0 else -int(-x + F(1, 2))
total = collections.Counter(); n = 0; origins = collections.Counter()
for (frame, band), v in edges.items():
    a, b = v[0][9], v[0][10]
    S = F(b[0] - a[0], b[1] - a[1]); s = rnd(S * U)
    away = (-(-abs(s) // 64) * 64) * (1 if s >= 0 else -1)
    n += len(v)
    for pairs in (False, True):
        for sign in (-1, 0, 1):
            tops = []
            for origin in range(4 if sign else 1):
                ev = []
                for frame_, band_, y, px, d, p, e, inner, outer, a_, b_ in v:
                    k = sign * ((px - origin) % 4)
                    base = ((y >> 1) * 2 * s + (y & 1) * away) if pairs else y * s
                    if left: A = 2048 * (px + 1) + k - 16 * p; lo, hi = (A - 15) * 64 - base, (A + 1) * 64 - base
                    else: A = 16 * p + 2048 * (px - 1) - k; lo, hi = A * 64 - base, (A + 16) * 64 - base
                    ev.append((lo, 1)); ev.append((hi, -1))
                ev.sort(key=lambda t: (t[0], t[1])); count = top = 0
                for value, step in ev:
                    count += step; top = max(top, count)
                tops.append(top)
            total[(pairs, sign)] += max(tops)
            if pairs and sign == (-1 if left else 1):
                o = tops.index(max(tops)); m = (min(a[0], b[0]) if left else max(a[0], b[0])) // 16
                origins[((o - m) % 4, m % 2)] += 1
for key in sorted(total): print("pairs" if key[0] else "single", {-1: "less k", 0: "no k", 1: "plus k"}[key[1]], total[key], "of", n)
print("origin less the outermost column (row), modulo 4, and its parity:", sorted(origins.items()))
