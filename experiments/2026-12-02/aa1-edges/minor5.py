"""Minor edges under minor4.py's rule: for each edge the slopes, in quarters of 1/2^17 of a
pixel a row, that some start meets every row with, beside the exact slope; and with the slope
cut toward 0, where the start then sits against the true line through the middle vertex and
through the far one.  usage: minor5.py <name>"""
import sys, pickle, collections, math
from fractions import Fraction as F
name = sys.argv[1]; left = "left" in name; U = 1 << 17
rows = pickle.load(open(f"build/aa1/{name}-rows.pkl", "rb"))
kind, side, edges, _, _ = pickle.load(open(f"build/aa1/{name}.pkl", "rb"))
third = {(f, b): t for f, b, a_, b_, t in edges}
by = collections.OrderedDict()
for r in rows: by.setdefault((r[0], r[1]), []).append(r)
def inward64(s4):     # a slope in quarter units, rounded inward to a whole 64 units; in quarter units
    return (-((-s4) // 256) * 256) if left else (s4 // 256) * 256
def window(v, s4, upper):
    lo, hi = -10**15, 10**15                 # of the start in quarter units
    for frame, band, y, px, d, p, e, inner, outer, a, b in v:
        base = ((y >> 1) * 2 + 1) * s4 - (1 - (y & 1)) * (-inward64(-s4)) if upper else (y >> 1) * 2 * s4 + (y & 1) * inward64(s4)
        if left: A = 2048 * (px + 1) - 16 * p; l, h = (A - 16) * 256 + 1 - base, A * 256 - base
        else: A = 16 * p + 2048 * (px - 1); l, h = A * 256 - base, (A + 16) * 256 - 1 - base
        lo, hi = max(lo, l), min(hi, h)
    return lo, hi
for key, v in by.items():
    a, b = v[0][9], v[0][10]; S = F(b[0] - a[0], b[1] - a[1]) * U; t = third[key]; upper = t[1] > b[1]
    c = int(abs(S) * 4) * (1 if S >= 0 else -1)
    fits = [s4 for s4 in range(c - 12, c + 13) if (lambda w: w[0] <= w[1])(window(v, s4, upper))]
    s4 = int(abs(S)) * 4 * (1 if S >= 0 else -1); lo, hi = window(v, s4, upper)
    mid, far = (b, a) if upper else (a, b)
    sgn = 1 if left else -1
    def rel(vx):        # the start less the line of this slope through vx, at row 0, inward, in units
        base = (vx[0] * U * 4 - vx[1] * s4) / 16 + (s4 if upper else 0)      # the reference rows' line: odd rows when upper
        return (sgn * (lo - base) / 4, sgn * (hi - base) / 4) if left else (sgn * (hi - base) / 4, sgn * (lo - base) / 4)
    print(f"f{key[0]} b{key[1]} {'upper' if upper else 'lower'} exact {float(S):9.2f} fits {min(fits) / 4 if fits else None}..{max(fits) / 4 if fits else None}"
          + (f"  start inward of the line through the middle vertex [{rel(mid)[0]:6.1f},{rel(mid)[1]:6.1f}], the far one [{rel(far)[0]:6.1f},{rel(far)[1]:6.1f}]" if lo <= hi else "  toward-0 slope UNMET"))
