"""Which stepping meets each minor edge whole, with the best start: rows singly, in pairs
from an even row or from an odd one, the odd member's offset the slope rounded away from 0 or
toward it; and slopes one either side of the rounded one. Listed by where the third vertex is
and which way the edge leans.  usage: minor3.py <name>"""
import sys, pickle, collections
from fractions import Fraction as F
name = sys.argv[1]; left = "left" in name; U = 1 << 17
rows = pickle.load(open(f"build/aa1/{name}-rows.pkl", "rb"))
kind, side, edges, _, _ = pickle.load(open(f"build/aa1/{name}.pkl", "rb"))
third = {(f, b): t for f, b, a_, b_, t in edges}
by = collections.OrderedDict()
for r in rows: by.setdefault((r[0], r[1]), []).append(r)
def rnd(x): return int(x + F(1, 2)) if x >= 0 else -int(-x + F(1, 2))
def away(s, q=64): return (-(-abs(s) // q) * q) * (1 if s >= 0 else -1)
def toward(s, q=64): return (abs(s) // q * q) * (1 if s >= 0 else -1)
def best(v, step):
    ev = []
    for frame, band, y, px, d, p, e, inner, outer, a, b in v:
        base = step(y)
        if left: A = 2048 * (px + 1) - 16 * p; l, h = (A - 16) * 64 + 1 - base, A * 64 - base
        else: A = 16 * p + 2048 * (px - 1); l, h = A * 64 - base, (A + 16) * 64 - 1 - base
        ev.append((l, 0)); ev.append((h, 1))
    ev.sort(); c = top = 0
    for value, kind in ev:
        if kind == 0: c += 1; top = max(top, c)
        else: c -= 1
    return top
tab = collections.Counter(); n = collections.Counter()
for key, v in by.items():
    a, b = v[0][9], v[0][10]; S = F(b[0] - a[0], b[1] - a[1]) * U; s0 = rnd(S); t = third[key]
    cls = ("third below" if t[1] > b[1] else "third above", "leans right" if s0 > 0 else "leans left")
    n[cls] += 1; ways = []
    for ds in (-1, 0, 1):
        s = s0 + ds
        W = {"single": lambda y: y * s,
             "even pairs away": lambda y: (y >> 1) * 2 * s + (y & 1) * away(s), "even pairs toward": lambda y: (y >> 1) * 2 * s + (y & 1) * toward(s),
             "odd pairs away": lambda y: ((y + 1) >> 1) * 2 * s - s + ((y + 1) & 1) * away(s), "odd pairs toward": lambda y: ((y + 1) >> 1) * 2 * s - s + ((y + 1) & 1) * toward(s)}
        for nm, f in W.items():
            if best(v, f) == len(v): ways.append((nm, ds)); tab[cls + (nm, ds)] += 1
    if not ways: tab[cls + ("none", 0)] += 1
for cls in sorted(n):
    print(cls, n[cls], "edges")
    for k, c in sorted(tab.items()):
        if k[:2] == cls: print("     ", k[2], f"slope {k[3]:+d}:" if k[2] != "none" else "", c)
