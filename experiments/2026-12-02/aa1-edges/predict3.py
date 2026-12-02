"""The whole rule with nothing fitted, scored on every data set given. The stepper is on the
true line at the edge's outermost vertex; x(row) = that + (rows from it, to the pair's even
row) * s + D on an odd row; X is x in 1/2^11 by `cut`; a left edge covers (2048 (px + 1) - X -
t k) >> 4 and a right edge (X' - 2048 (px - 1) + t k) >> 4."""
import pickle, sys, math
from fractions import Fraction as F
U = 2**17
def rnd(x): return int(x + F(1, 2)) if x >= 0 else -int(-x + F(1, 2))
CUTS = {"ceil": lambda x: -((-x) // 64), "floor": lambda x: x // 64, "floor+1": lambda x: x // 64 + 1,
        "floor of floored start": None}
def score(name, cut_left, cut_right, start=lambda v: v):
    rows = pickle.load(open(f"build/aa1/{name}-rows.pkl", "rb")); left = "left" in name
    ok = 0; cache = {}
    for frame, band, y, px, d, p, e, inner, outer, a, b in rows:
        if (a, b) not in cache:
            dy = b[1] - a[1]; s = rnd(F(b[0] - a[0], dy) * U)
            D = (-(-abs(s) // 64) * 64) * (1 if s >= 0 else -1)
            g = (((min(a[0], b[0]) // 16) + 1) & ~1) if left else (((max(a[0], b[0]) // 16) + 2) & ~1)
            v = min(a, b) if left else max(a, b)
            cache[(a, b)] = (s, D, g, start(F(v[0], 16) * U - F(v[1], 16) * s), 0 if dy & (dy - 1) == 0 else 1)
        s, D, g, x0, t = cache[(a, b)]
        x = x0 + 2 * (y >> 1) * s + (y & 1) * D
        k = t * ((px - g) % 4)
        cov = ((2048 * (px + 1) - k - CUTS[cut_left](x)) >> 4) if left else ((CUTS[cut_right](x) - 2048 * (px - 1) + k) >> 4)
        ok += cov == p
    return ok, len(rows), sum(r[5] == r[6] for r in rows)
for name in sys.argv[1:]:
    left = "left" in name
    base = score(name, "ceil", "floor")
    print(f"{name}: emulator now {base[2]} of {base[1]};", " ".join(f"{c}:{score(name, c, c)[0]}" for c in ("ceil", "floor", "floor+1")),
          " start floored:", " ".join(f"{c}:{score(name, c, c, lambda v: math.floor(v))[0]}" for c in ("ceil", "floor", "floor+1")),
          " start raised:", " ".join(f"{c}:{score(name, c, c, lambda v: math.ceil(v))[0]}" for c in ("ceil", "floor", "floor+1")))
