"""Whole rules with nothing fitted an edge, scored on every data set: as predict.py, with the
column's shortfall (k + extra) units where the height isn't a power of two, and the stepper
`below` under the true x at the edge's outermost vertex. Prints a table of extra by below."""
import pickle, sys, collections
from fractions import Fraction as F
U = 2**17
def rnd(x): return int(x + F(1, 2)) if x >= 0 else -int(-x + F(1, 2))
def score(name, extra, below):
    rows = pickle.load(open(f"build/aa1/{name}-rows.pkl", "rb")); left = "left" in name
    ok = 0; cache = {}
    for frame, band, y, px, d, p, e, inner, outer, a, b in rows:
        if (a, b) not in cache:
            dy = b[1] - a[1]; S = F(b[0] - a[0], dy); s = rnd(S * U)
            D = (-(-abs(s) // 64) * 64) * (1 if s >= 0 else -1)
            g = (((min(a[0], b[0]) // 16) + 1) & ~1) if left else (((max(a[0], b[0]) // 16) + 2) & ~1)
            v = min(a, b) if left else max(a, b)
            t = 0 if dy & (dy - 1) == 0 else 1
            cache[(a, b)] = (s, D, g, F(v[0], 16) * U - below, F(v[1], 16), t)
        s, D, g, x0, y0, t = cache[(a, b)]
        x = x0 + (2 * (y >> 1) - y0) * s + (y & 1) * D
        k = t * ((px - g) % 4 + extra)
        cov = ((2048 * (px + 1) - k - (x // 64)) >> 4) if left else (((x // 64) - 2048 * (px - 1) + k) >> 4)
        ok += cov == p
    return ok, len(rows), sum(r[5] == r[6] for r in rows)
for name in sys.argv[1:]:
    print(name, "emulator now", score(name, 0, 0)[2], "of", score(name, 0, 0)[1])
    for extra in (0, 1, 2):
        print(f"   extra {extra}:", " ".join(f"{below:+4}:{score(name, extra, below if 'left' in name else -below)[0]}" for below in (-128, -96, -64, -32, 0, 32, 64, 96)))
