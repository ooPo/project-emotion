"""The `minorthird` set's one edge, stepped at -3,870 with even rows on the line: for each
frame and band, the range of starts meeting the most rows, less the true line, in 1/2^17 of a
pixel inward; with the third vertex's height above the edge's top in rows.
usage: third2.py <name>"""
import sys, pickle, collections
from fractions import Fraction as F
name = sys.argv[1]; left = "left" in name; U = 1 << 17
rows = pickle.load(open(f"build/aa1/{name}-rows.pkl", "rb"))
kind, side, edges, _, _ = pickle.load(open(f"build/aa1/{name}.pkl", "rb"))
third = {(f, b): t for f, b, a_, b_, t in edges}
by = collections.OrderedDict()
for r in rows: by.setdefault((r[0], r[1]), []).append(r)
def in64(s): return -((-s) // 64) * 64 if left else (s // 64) * 64
table = collections.defaultdict(dict)
for key, v in by.items():
    a, b = v[0][9], v[0][10]; t = third[key]
    S = F(b[0] - a[0], b[1] - a[1]) * U; s = int(abs(S)) * (1 if S >= 0 else -1)
    ev = []
    for frame, band, y, px, d, p, e, inner, outer, a_, b_ in v:
        base = (y >> 1) * 2 * s + (y & 1) * in64(s)
        if left: A = 2048 * (px + 1) - 16 * p; l, h = (A - 16) * 64 + 1 - base, A * 64 - base
        else: A = 16 * p + 2048 * (px - 1); l, h = A * 64 - base, (A + 16) * 64 - 1 - base
        ev.append((l, 0)); ev.append((h, 1))
    ev.sort(); c = top = 0; lo = hi = None
    for value, k in ev:
        if k == 0:
            c += 1
            if c > top: top, lo, hi = c, value, None
        else:
            if c == top and hi is None: hi = value
            c -= 1
    x0 = F(a[0], 16) * U - F(a[1], 16) * S
    H = F(a[1] - t[1], 16); sg = 1 if left else -1
    w = (float(lo - x0), float(hi - x0)) if left else (float(x0 - hi), float(x0 - lo))
    table[key[0]][key[1]] = (w, float(H), len(v) - top, float(S - s) if left else float(s - S))
for f in sorted(table):
    H = table[f][0][1]
    print(f"third {H:6.1f} rows above:", " ".join(f"[{w[0]:5.0f},{w[1]:5.0f}]{'*' * miss}" for w, H_, miss, cut in (table[f][b] for b in sorted(table[f]))))
