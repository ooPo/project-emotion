"""The rule with nothing fitted, scored on every set given. The line of slope s (dx/dy to the
nearest 1/2^17) through the edge's outermost vertex, moved `add` inward; rows in pairs (an even
row and the odd one after it): the row of a pair nearer the outermost vertex is on the line,
the other |D| further inward, D being s rounded away from 0 to 64 (with `half`, an s that is
an odd multiple of 32 is left alone). Columns in groups of four, counted from the third, a
unit of 1/2^11 short each, where the height isn't a power of two.

usage: rule3.py <add> <half: 0|1> <names...>"""
import pickle, sys, collections, math
from fractions import Fraction as F
U = 2**17; add = int(sys.argv[1]); half = int(sys.argv[2])
def rnd(x): return int(x + F(1, 2)) if x >= 0 else -int(-x + F(1, 2))
def edge(a, b, left):
    dy = b[1] - a[1]; s = rnd(F(b[0] - a[0], dy) * U)
    D = (-(-abs(s) // 64) * 64) * (1 if s >= 0 else -1)
    if half and s % 64 == 32: D = s
    o = min(a, b) if left else max(a, b)
    g = ((o[0] // 16 + 1) & ~1) if left else ((o[0] // 16 + 2) & ~1)
    inward = 1 if left else -1
    x0 = F(o[0], 16) * U - F(o[1], 16) * s + inward * add
    # which row of a pair is on the line: the even one when the outermost vertex is the top
    even_on = o is a
    return s, D, g, x0, 0 if dy & (dy - 1) == 0 else 1, even_on
for name in sys.argv[3:]:
    rows = pickle.load(open(f"build/aa1/{name}-rows.pkl", "rb")); left = "left" in name
    ok = emu = 0; cache = {}; per = collections.Counter(); miss = collections.Counter()
    for frame, band, y, px, d, p, e, inner, outer, a, b in rows:
        if (a, b) not in cache: cache[(a, b)] = edge(a, b, left)
        s, D, g, x0, t, even_on = cache[(a, b)]
        if even_on: x = x0 + 2 * (y >> 1) * s + (y & 1) * D
        else: x = x0 + (2 * (y >> 1) + 1) * s - (1 - (y & 1)) * D
        k = t * ((px - g) % 4 - 2)
        X = math.floor(x / 64)
        cov = ((2048 * (px + 1) - k - X) >> 4) if left else ((X - 2048 * (px - 1) + k) >> 4)
        ok += cov == p; emu += e == p
        if cov != p: per[(frame, band)] += 1; miss[cov - p] += 1
    print(f"{name}: {ok} of {len(rows)} ({100 * ok / len(rows):.1f}%; emulator now {emu}); misses {dict(miss)}; worst edges {per.most_common(4)}")
