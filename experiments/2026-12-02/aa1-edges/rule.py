"""The rule so far with nothing fitted, scored on every set given and its misses listed: x is
the true line (through the top vertex, slope s rounded to 1/2^17) plus `add`; rows in pairs;
columns counted from a group's third where the height isn't a power of two.

usage: rule.py <add> <names...>"""
import pickle, sys, collections, math
from fractions import Fraction as F
U = 2**17; add = int(sys.argv[1])
def rnd(x): return int(x + F(1, 2)) if x >= 0 else -int(-x + F(1, 2))
for name in sys.argv[2:]:
    rows = pickle.load(open(f"build/aa1/{name}-rows.pkl", "rb")); left = "left" in name
    ok = 0; cache = {}; miss = collections.Counter(); per = collections.Counter(); emu = 0
    for frame, band, y, px, d, p, e, inner, outer, a, b in rows:
        if (a, b) not in cache:
            dy = b[1] - a[1]; s = rnd(F(b[0] - a[0], dy) * U)
            D = (-(-abs(s) // 64) * 64) * (1 if s >= 0 else -1)
            g = (((min(a[0], b[0]) // 16) + 1) & ~1) if left else (((max(a[0], b[0]) // 16) + 2) & ~1)
            cache[(a, b)] = (s, D, g, F(a[0], 16) * U - F(a[1], 16) * s + add, 0 if dy & (dy - 1) == 0 else 1)
        s, D, g, x0, t = cache[(a, b)]
        x = x0 + 2 * (y >> 1) * s + (y & 1) * D
        k = t * ((px - g) % 4 - 2)
        X = math.floor(x / 64)
        cov = ((2048 * (px + 1) - k - X) >> 4) if left else ((X - 2048 * (px - 1) + k) >> 4)
        ok += cov == p; emu += e == p
        if cov != p:
            miss[(cov - p, y & 1, (px - g) % 4)] += 1; per[(frame, band, s % 64, b[1] - a[1])] += 1
    print(f"{name}: {ok} of {len(rows)} (emulator now {emu})")
    print("   misses by (rule less console, odd row, column in group):", sorted(miss.items()))
    print("   by edge (frame, band, s mod 64, height):", sorted(per.items()))
