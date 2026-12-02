"""The minor steep edge's rule with nothing fitted, scored on the sets given: the line of slope
s (dx/dy to 1/2^17: to nearest when the edge's outermost vertex is the triangle's middle one, cut toward 0 otherwise) through the point where the edge's true line crosses the
third vertex's row, moved `add` inward; rows in pairs, the one nearer the middle vertex on the
line and the other s rounded inward to 64 from it; coverage (2048 (px + 1) - ceil(x / 64)) >> 4
for a left edge, (floor(x / 64) - 2048 (px - 1)) >> 4 for a right one.
usage: minorrule.py <add> <names...>"""
import sys, pickle, collections, math
from fractions import Fraction as F
U = 1 << 17; add = int(sys.argv[1])
for name in sys.argv[2:]:
    left = "left" in name
    rows = pickle.load(open(f"build/aa1/{name}-rows.pkl", "rb"))
    kind, side, edges, _, _ = pickle.load(open(f"build/aa1/{name}.pkl", "rb"))
    third = {(f, b): t for f, b, a_, b_, t in edges}
    cache = {}; ok = emu = 0; cls = collections.Counter(); tot = collections.Counter()
    for frame, band, y, px, d, p, e, inner, outer, a, b in rows:
        if (frame, band) not in cache:
            t = third[(frame, band)]; upper = t[1] > b[1]
            S = F(b[0] - a[0], b[1] - a[1]) * U
            # The slope is rounded to nearest when the edge's outermost vertex is the triangle's
            # middle one, and cut toward 0 when it's the one on the tallest edge.
            outer_is_top = (S > 0) == left
            if outer_is_top != upper: s = int(abs(S) + F(1, 2)) * (1 if S >= 0 else -1)
            else: s = int(abs(S)) * (1 if S >= 0 else -1)
            D = (-((-s) // 64) * 64) if left else (s // 64) * 64                 # s rounded inward
            Dn = -((-((s)) // 64) * 64) if not left else (s // 64) * 64           # -s rounded inward, negated: s rounded outward
            xt = F(a[0], 16) * U + F(t[1] - a[1], 16) * S                          # the true line at the third vertex's row
            x0 = xt - F(t[1], 16) * s + (add if left else -add)
            cache[(frame, band)] = (s, D, Dn, x0, upper)
        s, D, Dn, x0, upper = cache[(frame, band)]
        if upper: x = x0 + ((y >> 1) * 2 + 1) * s - (1 - (y & 1)) * Dn
        else: x = x0 + (y >> 1) * 2 * s + (y & 1) * D
        cov = ((2048 * (px + 1) - math.ceil(x / 64)) >> 4) if left else ((math.floor(x / 64) - 2048 * (px - 1)) >> 4)
        key = ("upper" if upper else "lower", "leans right" if s > 0 else "leans left")
        tot[key] += 1; cls[key] += cov == p; ok += cov == p; emu += e == p
    print(f"{name}: {ok} of {len(rows)} ({100 * ok / len(rows):.1f}%; distance {100 * emu / len(rows):.1f}%)", {" ".join(k): f"{100 * cls[k] / tot[k]:.1f}%" for k in sorted(tot)})
