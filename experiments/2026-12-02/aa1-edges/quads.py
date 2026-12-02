"""Shallow edges: is the minor coordinate stepped a group of four columns at a time, with the
columns inside a group offset by a coarser slope? y(x) = start + ((x - o) >> 2) * 4s + j *
offset, j = (x - o) & 3, in 1/2^17 of a pixel, coverage in eleven bits with no further term.
Tries each origin o modulo 4 and ways of making the offset; the start is the best for an edge."""
import pickle, sys, collections
from fractions import Fraction as F
name = sys.argv[1]
rows = pickle.load(open(f"build/aa1/{name}-rows.pkl", "rb"))
left = "left" in name
edges = collections.OrderedDict()
for r in rows: edges.setdefault((r[0], r[1]), []).append(r)
U = 2**17
def rnd(x): return int(x + F(1, 2)) if x >= 0 else -int(-x + F(1, 2))
def away(s, q=64): return (-(-abs(s) // q) * q) * (1 if s >= 0 else -1)
def toward(s, q=64): return (abs(s) // q * q) * (1 if s >= 0 else -1)
WAYS = {"j*s": lambda s, j: j * s, "j*away(s)": lambda s, j: j * away(s), "away(j*s)": lambda s, j: away(j * s),
        "j*toward(s)": lambda s, j: j * toward(s), "toward(j*s)": lambda s, j: toward(j * s),
        "j*floor(s)": lambda s, j: j * (s // 64 * 64), "j*ceil(s)": lambda s, j: j * (-(-s // 64) * 64),
        "j*away32": lambda s, j: j * away(s, 32), "j*round64": lambda s, j: j * ((s + 32) // 64 * 64)}
total = collections.Counter(); n = 0; origins = collections.Counter()
for (frame, band), v in edges.items():
    a, b = v[0][9], v[0][10]
    S = F(b[0] - a[0], b[1] - a[1]); s = rnd(S * U); n += len(v)
    for way, f in WAYS.items():
        tops = []
        for o in range(4):
            ev = []
            for frame_, band_, y, px, d, p, e, inner, outer, a_, b_ in v:
                base = ((y - o) >> 2) * 4 * s + f(s, (y - o) & 3)
                if left: A = 2048 * (px + 1) - 16 * p; lo, hi = (A - 15) * 64 - base, (A + 1) * 64 - base
                else: A = 16 * p + 2048 * (px - 1); lo, hi = A * 64 - base, (A + 16) * 64 - base
                ev.append((lo, 1)); ev.append((hi, -1))
            ev.sort(key=lambda t: (t[0], t[1])); count = top = 0
            for value, step in ev:
                count += step; top = max(top, count)
            tops.append(top)
        total[way] += max(tops)
        if way == "j*away(s)": origins[tops.index(max(tops))] += 1
for way in WAYS: print(f"  {way:14} {total[way]} of {n}")
print("  best origin modulo 4 with j*away(s):", sorted(origins.items()))
