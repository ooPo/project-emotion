"""An edge that isn't its triangle's tallest, as a plain stepper: x(row) = start + row * s, no
pairs and no shortfall across, coverage (2048 (px + 1) - ceil(x / 64)) >> 4 (left) or
(floor(x / 64) - 2048 (px - 1)) >> 4 (right). For each edge, the slopes near the rounded one
that some start meets every row with, and for the rounded slope where the start sits against
the true line through each end (in 1/2^17 of a pixel, inward).  usage: minor.py <name>"""
import sys, pickle, collections
from fractions import Fraction as F
name = sys.argv[1]; left = "left" in name; U = 1 << 17
rows = pickle.load(open(f"build/aa1/{name}-rows.pkl", "rb"))
kind, side, edges, _, _ = pickle.load(open(f"build/aa1/{name}.pkl", "rb"))
third = {(f, b): t for f, b, a_, b_, t in edges}
by = collections.OrderedDict()
for r in rows: by.setdefault((r[0], r[1]), []).append(r)
def rnd(x): return int(x + F(1, 2)) if x >= 0 else -int(-x + F(1, 2))
def window(v, s):
    lo, hi = -10**12, 10**12          # of x at row 0 times 16, inward
    for frame, band, y, px, d, p, e, inner, outer, a, b in v:
        if left: A = 2048 * (px + 1) - 16 * p; l, h = (A - 16) * 1024 + 1 - y * s * 16, A * 1024 - y * s * 16
        else: A = 16 * p + 2048 * (px - 1); l, h = A * 1024 - y * s * 16, (A + 16) * 1024 - 1 - y * s * 16
        lo, hi = max(lo, l), min(hi, h)
    return lo, hi
for (frame, band), v in by.items():
    a, b = v[0][9], v[0][10]; t = third[(frame, band)]
    S = F(b[0] - a[0], b[1] - a[1]) * U; s = rnd(S)
    fits = [d for d in range(-3, 4) if (lambda w: w[0] <= w[1])(window(v, s + d))]
    lo, hi = window(v, s)
    at_a = a[0] * U - a[1] * s; at_b = b[0] * U - b[1] * s   # the line of slope s through each end, at row 0, times 16
    sign = 1 if left else -1
    print(f"f{frame} b{band} {'third below' if t[1] > b[1] else 'third above'} s={s:6} (exact {float(S):9.2f}) slopes that fit, less s: {fits}; "
          + (f"start inward of the line through the top by [{sign * (lo - at_a) / 16 if left else sign * (hi - at_a) / 16:7.1f},{sign * (hi - at_a) / 16 if left else sign * (lo - at_a) / 16:7.1f}], the bottom by [{sign * (lo - at_b) / 16 if left else sign * (hi - at_b) / 16:7.1f},{sign * (hi - at_b) / 16 if left else sign * (lo - at_b) / 16:7.1f}]" if lo <= hi else "UNMET"))
