"""For edges whose slope the console holds exactly: which whole number of 1/2^11 the stepping's
x must be at row 0, against the true line's there. The column count inside a group runs from
`first` (0: from the group's first column; -2: from its third). Printed by height: the true
x's part under a unit (of 64), and the console's units less the true x's floor.

usage: units.py <name> [first]"""
import pickle, sys, collections, math
from fractions import Fraction as F
name = sys.argv[1]; first = int(sys.argv[2]) if len(sys.argv) > 2 else 0
rows = pickle.load(open(f"build/aa1/{name}-rows.pkl", "rb")); left = "left" in name
edges = collections.OrderedDict()
for r in rows: edges.setdefault((r[0], r[1]), []).append(r)
U = 2**17
tab = collections.defaultdict(list)
for (frame, band), v in edges.items():
    a, b = v[0][9], v[0][10]
    dy = b[1] - a[1]; S = F(b[0] - a[0], dy) * U
    if S.denominator != 1: continue
    s = int(S); t = 0 if dy & (dy - 1) == 0 else 1
    g = (((min(a[0], b[0]) // 16) + 1) & ~1) if left else (((max(a[0], b[0]) // 16) + 2) & ~1)
    D = (-(-abs(s) // 64) * 64) * (1 if s >= 0 else -1)
    lo, hi = -10**12, 10**12
    for frame_, band_, y, px, d, p, e, inner, outer, a_, b_ in v:
        k = t * ((px - g) % 4 + first)
        base = (y >> 1) * 2 * s + (y & 1) * D
        if left: A = 2048 * (px + 1) - k - 16 * p; l, h = (A - 15) * 64 - base, (A + 1) * 64 - base
        else: A = 16 * p + 2048 * (px - 1) - k; l, h = A * 64 - base, (A + 16) * 64 - base
        lo, hi = max(lo, l), min(hi, h)
    x0 = F(a[0], 16) * U - F(a[1], 16) * s
    if lo >= hi: tab[dy].append((float(x0 % 64), "not met", s)); continue
    n = sorted({math.floor(F(e, 64)) - math.floor(x0 / 64) for e in (lo, hi - 1)})
    tab[dy].append((float(x0 % 64), n, s, a[1] % 16, s % 64, (hi - lo)))
for dy in sorted(tab):
    print("height", dy)
    for row in sorted(tab[dy], key=lambda r: r[0]): print("   x part", f"{row[0]:5.1f}", " units over floor:", row[1], " s", row[2], *row[3:])
