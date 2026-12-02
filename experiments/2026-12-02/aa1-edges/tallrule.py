"""A shallow tallest edge's rule with nothing fitted: the line of slope s (dy/dx cut toward 0
to 1/2^17) through the edge's inner end (the lower end of a top edge, the upper of a bottom
one), moved `add` inward; coverage (2048 (py + 1) - ceil(y / 64)) >> 4 for a top edge and
(floor(y / 64) - 2048 (py - 1)) >> 4 for a bottom one.  usage: tallrule.py <names...>"""
import pickle, sys, collections, math
from fractions import Fraction as F
U = 1 << 17
for name in sys.argv[1:]:
    top = "top" in name
    rows = pickle.load(open(f"build/aa1/{name}-tall.pkl", "rb"))
    res = {}
    for anchor in ("inner", "outer"):
        for add in (0, 8, 16, 32, 48, 64):
            ok = 0; cache = {}
            for frame, band, x, py, p, em, a, b, t in rows:
                if (a, b) not in cache:
                    S = F(b[1] - a[1], b[0] - a[0]) * U; s = int(abs(S)) * (1 if S >= 0 else -1)
                    lower, upper = (a, b) if a[1] > b[1] else (b, a)
                    v = (lower if top else upper) if anchor == "inner" else (upper if top else lower)
                    cache[(a, b)] = (s, F(v[1], 16) * U - F(v[0], 16) * s + (add if top else -add))
                s, y0 = cache[(a, b)]; y = y0 + x * s
                cov = ((2048 * (py + 1) - math.ceil(y / 64)) >> 4) if top else ((math.floor(y / 64) - 2048 * (py - 1)) >> 4)
                ok += max(0, min(128, cov)) == p
            res[(anchor, add)] = ok
    print(name, len(rows), "pixels; emulator now", sum(r[4] == r[5] for r in rows), {f"{k[0]} {k[1]}": v for k, v in res.items()})
