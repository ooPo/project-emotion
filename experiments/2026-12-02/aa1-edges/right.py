"""Right edges by the left edges' rule turned round: rows in pairs, and coverage = (floor(x /
64) - 2048 (px - 1) + sign * k) >> 4 with k = (px - origin) mod 4. Tries each sign and each
origin modulo 4 an edge, with the best start, and counts the rows met; prints which origin won
beside the edge's greatest x."""
import pickle, sys, collections
from fractions import Fraction as F
name = sys.argv[1]
rows = pickle.load(open(f"build/aa1/{name}-rows.pkl", "rb"))
edges = collections.OrderedDict()
for r in rows: edges.setdefault((r[0], r[1]), []).append(r)
U = 2**17
def rnd(x): return int(x + F(1, 2)) if x >= 0 else -int(-x + F(1, 2))
total = collections.Counter(); n = 0; wins = collections.Counter()
for (frame, band), v in edges.items():
    a, b = v[0][9], v[0][10]
    S = F(b[0] - a[0], b[1] - a[1]); s = rnd(S * U)
    D = (-(-abs(s) // 64) * 64) * (1 if s >= 0 else -1)
    n += len(v); best = {}
    for sign in (-1, 0, 1):
        for origin in range(4):
            ev = []
            for frame_, band_, y, px, d, p, e, inner, outer, a_, b_ in v:
                k = sign * ((px - origin) % 4)
                base = (y >> 1) * 2 * s + (y & 1) * D
                # 16 p <= f - 2048 (px - 1) + k < 16 (p + 1)
                A = 16 * p + 2048 * (px - 1) - k
                ev.append((A * 64 - base, 1)); ev.append(((A + 16) * 64 - base, -1))
            ev.sort(key=lambda t: (t[0], t[1])); count = top = 0
            for value, step in ev:
                count += step; top = max(top, count)
            best[(sign, origin)] = top
    for sign in (-1, 0, 1):
        o = max(range(4), key=lambda o: best[(sign, o)]); total[sign] += best[(sign, o)]
        if sign: wins[(sign, (o - max(a[0], b[0]) // 16) % 4, (max(a[0], b[0]) // 16) % 2)] += 1
print({sign: t for sign, t in total.items()}, "of", n)
print("winning origin less the greatest x's column, modulo 4, and that column's parity:", sorted(wins.items()))
