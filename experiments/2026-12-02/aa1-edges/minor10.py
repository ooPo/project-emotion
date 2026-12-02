"""Where along its length does a minor edge's stepping agree with its true line? With the slope
cut toward 0 the stepped line parts from the true one by the cut each row: the row where they
meet (within 2/2^17 of a pixel), as rows from the triangle's top, beside the rows of the edge's
ends and the triangle's height.  usage: minor10.py <name>"""
import sys, pickle, collections, math
from fractions import Fraction as F
name = sys.argv[1]; left = "left" in name; U = 1 << 17
rows = pickle.load(open(f"build/aa1/{name}-rows.pkl", "rb"))
kind, side, edges, _, _ = pickle.load(open(f"build/aa1/{name}.pkl", "rb"))
third = {(f, b): t for f, b, a_, b_, t in edges}
by = collections.OrderedDict()
for r in rows: by.setdefault((r[0], r[1]), []).append(r)
sys.argv = sys.argv[:2]
from minor6 import window
for key, v in by.items():
    a, b = v[0][9], v[0][10]; t = third[key]; upper = t[1] > b[1]
    S = F(b[0] - a[0], b[1] - a[1]) * U; s = int(abs(S)) * (1 if S >= 0 else -1); e = float(s - S)
    lo, hi = window(v, s, upper)
    if lo > hi or abs(e) < 0.2: continue
    x0 = F(a[0], 16) * U - F(a[1], 16) * S          # the true line at row 0
    # stepped(row) - true(row) = (start - x0) + e * row; zero (to within 2) at:
    r1, r2 = sorted(((2 - float(lo - x0)) / e, (2 - float(hi - x0)) / e))
    top = min(a[1], b[1], t[1]) / 16
    print(f"   {'upper' if upper else 'lower'} cut {e:+.2f}: they meet {r1 - top:7.1f} to {r2 - top:7.1f} rows below the triangle's top; the edge runs {a[1] / 16 - top:6.1f} to {b[1] / 16 - top:6.1f}, the triangle {max(a[1], b[1], t[1]) / 16 - top:6.1f}")
