"""Is a minor edge stepped on from the triangle's other minor edge, without starting again at
the middle vertex? The line runs from the far apex (the other minor edge's end on the tallest
edge) at the other edge's slope, rounded each way, to the middle vertex's row, and from there
at this edge's slope cut toward 0. For each rounding, the window of what must be added inward
on each edge, and how many edges one constant serves.  usage: minor11.py <name> [list]"""
import sys, pickle, collections, math
from fractions import Fraction as F
name = sys.argv[1]; show = len(sys.argv) > 2; left = "left" in name; U = 1 << 17
rows = pickle.load(open(f"build/aa1/{name}-rows.pkl", "rb"))
kind, side, edges, _, _ = pickle.load(open(f"build/aa1/{name}.pkl", "rb"))
third = {(f, b): t for f, b, a_, b_, t in edges}
by = collections.OrderedDict()
for r in rows: by.setdefault((r[0], r[1]), []).append(r)
sys.argv = sys.argv[:2]
from minor6 import window, R
for nm, rr in R.items():
    offs = []
    for key, v in by.items():
        a, b = v[0][9], v[0][10]; t = third[key]; upper = t[1] > b[1]
        S = F(b[0] - a[0], b[1] - a[1]) * U; s = int(abs(S)) * (1 if S >= 0 else -1)
        lo, hi = window(v, s, upper)
        if lo > hi: continue
        mid = b if upper else a
        So = F(mid[0] - t[0], mid[1] - t[1]) * U; so = rr(So)             # the other minor edge, apex to middle vertex
        x_mid = F(t[0], 16) * U + F(mid[1] - t[1], 16) * so               # stepped to the middle vertex's row
        x0 = x_mid - F(mid[1], 16) * s
        w = (float(lo - x0), float(hi - x0)) if left else (float(x0 - hi), float(x0 - lo))
        offs.append((w, upper, float(S), float(So)))
    ev = sorted([(w[0], 0) for w, *_ in offs] + [(w[1], 1) for w, *_ in offs]); c = top = 0; at = None
    for value, k in ev:
        if k == 0:
            c += 1
            if c > top: top, at = c, value
        else: c -= 1
    print(f"other edge's slope {nm}: one constant ({at:.1f}) serves {top} of {len(offs)} edges with a window")
    if show and nm == sys.argv[1 + 0] or (show and nm == "to0"):
        for w, upper, S_, So_ in sorted(offs, key=lambda o: o[1]): print(f"      {'upper' if upper else 'lower'} slope {S_:10.2f} other {So_:11.2f}: [{w[0]:7.1f},{w[1]:7.1f}]")
