"""rule.py over anchors and added offsets: the line of slope s through the edge's top, bottom,
outermost or innermost vertex, plus `add`; scored with nothing fitted on each set given."""
import pickle, sys, collections, math
from fractions import Fraction as F
U = 2**17
def rnd(x): return int(x + F(1, 2)) if x >= 0 else -int(-x + F(1, 2))
ANCHOR = {"top": lambda a, b, left: a, "bottom": lambda a, b, left: b, "outer": lambda a, b, left: (min(a, b) if left else max(a, b)),
          "inner": lambda a, b, left: (max(a, b) if left else min(a, b))}
ADDS = range(-32, 161, 16)
for name in sys.argv[1:]:
    rows = pickle.load(open(f"build/aa1/{name}-rows.pkl", "rb")); left = "left" in name
    sign = 1 if left else -1
    print(name, "emulator now", sum(r[5] == r[6] for r in rows), "of", len(rows), "  adds", list(ADDS))
    for an in ANCHOR:
        ok = collections.Counter(); cache = {}
        for frame, band, y, px, d, p, e, inner, outer, a, b in rows:
            if (a, b) not in cache:
                dy = b[1] - a[1]; s = rnd(F(b[0] - a[0], dy) * U)
                D = (-(-abs(s) // 64) * 64) * (1 if s >= 0 else -1)
                g = (((min(a[0], b[0]) // 16) + 1) & ~1) if left else (((max(a[0], b[0]) // 16) + 2) & ~1)
                v = ANCHOR[an](a, b, left)
                cache[(a, b)] = (s, D, g, F(v[0], 16) * U - F(v[1], 16) * s, 0 if dy & (dy - 1) == 0 else 1)
            s, D, g, x0, t = cache[(a, b)]
            x = x0 + 2 * (y >> 1) * s + (y & 1) * D
            k = t * ((px - g) % 4 - 2)
            for add in ADDS:
                X = math.floor((x + sign * add) / 64)
                cov = ((2048 * (px + 1) - k - X) >> 4) if left else ((X - 2048 * (px - 1) + k) >> 4)
                ok[add] += cov == p
        print(f"   {an:6}", " ".join(str(ok[add]) for add in ADDS))
