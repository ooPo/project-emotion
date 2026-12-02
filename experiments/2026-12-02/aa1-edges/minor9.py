"""Does a minor edge's stepping run from the triangle's top? Its true line is carried up to an
anchor row (the triangle's top vertex's, or its bottom's) and stepped from there at the slope
cut toward 0: the window of what must be added inward, for each edge.
usage: minor9.py <name> [top|bottom]"""
import sys, pickle, collections, math
from fractions import Fraction as F
name = sys.argv[1]; which = sys.argv[2] if len(sys.argv) > 2 else "top"; left = "left" in name; U = 1 << 17
rows = pickle.load(open(f"build/aa1/{name}-rows.pkl", "rb"))
kind, side, edges, _, _ = pickle.load(open(f"build/aa1/{name}.pkl", "rb"))
third = {(f, b): t for f, b, a_, b_, t in edges}
by = collections.OrderedDict()
for r in rows: by.setdefault((r[0], r[1]), []).append(r)
sys.argv = sys.argv[:2]
from minor6 import window
out = []
for key, v in by.items():
    a, b = v[0][9], v[0][10]; t = third[key]; upper = t[1] > b[1]
    S = F(b[0] - a[0], b[1] - a[1]) * U; s = int(abs(S)) * (1 if S >= 0 else -1)
    lo, hi = window(v, s, upper)
    if lo > hi: continue
    ys = [a[1], b[1], t[1]]; ay = F(min(ys) if which == "top" else max(ys), 16)      # the anchor row, in pixels
    x_anchor = F(a[0], 16) * U + (ay - F(a[1], 16)) * S                                # the true line there
    x0 = x_anchor - ay * s                                                             # stepped back to row 0
    sgn = 1 if left else -1
    w = (float(lo - x0), float(hi - x0)) if left else (float(x0 - hi), float(x0 - lo))
    out.append(("upper" if upper else "lower", float(S), w))
for o in sorted(out): print(f"   {o[0]} exact {o[1]:10.2f}: inward by [{o[2][0]:7.1f},{o[2][1]:7.1f}]")
