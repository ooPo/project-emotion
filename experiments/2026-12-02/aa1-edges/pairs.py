"""Rows in pairs: x(row) = E0 + (row >> 1) * 2s + (row & 1) * D, in 1/2^17 of a pixel; coverage
= (2048 (px + 1) - k - floor(x / 64)) >> 4. For each edge and each way of making D from the
slope s, the rows met with the best E0; and for the best D the range of E0 that meets them, as
how far below the exact x of row 0 it is."""
import pickle, sys, collections
from fractions import Fraction as F
name = sys.argv[1]
rows = pickle.load(open(f"build/aa1/{name}-rows.pkl", "rb"))
edges = collections.OrderedDict()
for r in rows: edges.setdefault((r[0], r[1]), []).append(r)
U = 2**17
def rnd(x): return int(x + F(1, 2)) if x >= 0 else -int(-x + F(1, 2))
WAYS = {"s": lambda s: s, "away": lambda s: (-(-abs(s) // 64) * 64) * (1 if s >= 0 else -1),
        "toward": lambda s: (abs(s) // 64 * 64) * (1 if s >= 0 else -1), "floor": lambda s: s // 64 * 64, "ceil": lambda s: -(-s // 64) * 64}
tally = collections.Counter(); total = 0
for (frame, band), v in edges.items():
    a, b = v[0][9], v[0][10]
    g = ((min(a[0], b[0]) // 16) + 1) & ~1
    S = F(b[0] - a[0], b[1] - a[1]); s = rnd(S * U)
    exact = (F(a[0]) + (0 - a[1]) * S) / 16 * U
    line = []
    for way, f in WAYS.items():
        D = f(s); ev = []
        for frame_, band_, y, px, d, p, e, inner, outer, a_, b_ in v:
            A = 2048 * (px + 1) - (px - g) % 4 - 16 * p
            base = (y >> 1) * 2 * s + (y & 1) * D
            ev.append(((A - 15) * 64 - base, 1)); ev.append(((A + 1) * 64 - base, -1))
        ev.sort(key=lambda t: (t[0], t[1])); count = top = 0; at = None
        for i, (value, step) in enumerate(ev):
            count += step
            if count > top: top, at = count, (value, ev[i + 1][0])
        tally[way] += top; line.append((way, top, at))
    total += len(v)
    best = max(line, key=lambda t: t[1])
    print(f"f{frame} b{band} x={a[0]//16}+{a[0]%16:2}/16 ya={a[1]:3} s={s:6} " + " ".join(f"{w}:{t}" for w, t, _ in line) + f" of {len(v)}; {best[0]}: E0 below exact by ({float(exact-best[2][1]):7.1f},{float(exact-best[2][0]):7.1f}]")
print({w: t for w, t in tally.items()}, "of", total)
