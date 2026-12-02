"""Each minor edge's slope as the console steps it (the whole slope that, with the pairing of
its kind and the best start, meets the most rows; kept when one slope stands alone), beside
the triangle's other slopes: what rounding of the tallest edge's slope T and of the difference
S - T would add up to it.  usage: minor12.py <names...>"""
import sys, pickle, collections, math
from fractions import Fraction as F
U = 1 << 17
def rnd(x): return int(x + F(1, 2)) if x >= 0 else -int(-x + F(1, 2))
out = []
for name in sys.argv[1:]:
    left = "left" in name
    rows = pickle.load(open(f"build/aa1/{name}-rows.pkl", "rb"))
    kind, side, edges, _, _ = pickle.load(open(f"build/aa1/{name}.pkl", "rb"))
    third = {(f, b): t for f, b, a_, b_, t in edges}
    by = collections.OrderedDict()
    for r in rows: by.setdefault((r[0], r[1]), []).append(r)
    def in64(s): return -((-s) // 64) * 64 if left else (s // 64) * 64
    def out64(s): return (s // 64) * 64 if left else -((-s) // 64) * 64
    for key, v in by.items():
        a, b = v[0][9], v[0][10]; t = third[key]; upper = t[1] > b[1]
        S = F(b[0] - a[0], b[1] - a[1]) * U; best = []
        for s in range(math.floor(S) - 2, math.floor(S) + 4):
            ev = []
            for frame, band, y, px, d, p, e, inner, outer, a_, b_ in v:
                base = ((y >> 1) * 2 + 1) * s - (1 - (y & 1)) * out64(s) if upper else (y >> 1) * 2 * s + (y & 1) * in64(s)
                if left: A = 2048 * (px + 1) - 16 * p; l, h = (A - 16) * 64 + 1 - base, A * 64 - base
                else: A = 16 * p + 2048 * (px - 1); l, h = A * 64 - base, (A + 16) * 64 - 1 - base
                ev.append((l, 0)); ev.append((h, 1))
            ev.sort(); c = top = 0
            for value, k in ev:
                if k == 0: c += 1; top = max(top, c)
                else: c -= 1
            best.append((top, s))
        best.sort(reverse=True)
        if best[0][0] < len(v) - 2 or best[1][0] > best[0][0] - 3: continue
        s = best[0][1]
        sh = a if upper else b
        T = F(t[0] - sh[0], t[1] - sh[1]) * U
        out.append(("upper" if upper else "lower", float(S), s, float(T), float(S - T)))
seen = set()
for o in sorted(out):
    if o in seen: continue
    seen.add(o)
    kind_, S, s, T, W = o
    ways = [f"T {n1} + W {n2}" for n1, r1 in (("down", math.floor), ("up", math.ceil)) for n2, r2 in (("down", math.floor), ("up", math.ceil)) if r1(T) + r2(W) == s]
    print(f"{kind_} S {S:10.2f} console {s:6} ({'down' if s == math.floor(S) else 'up' if s == math.ceil(S) else '?'})  T {T:11.2f}  W {W:11.2f}  {'; '.join(ways)}")
