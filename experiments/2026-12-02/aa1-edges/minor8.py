"""Is a minor edge the tallest edge's line plus a width that grows from the vertex they share?
x(row) = anchor + (row - anchor's row) * sT + (row - shared vertex's row) * sW, sT the tallest
edge's slope and sW the difference of the two slopes, each rounded its own way; the anchor
either end of the tallest edge. For each choice, how many minor edges' windows (minor5.py's
stepping, the slope sT + sW) hold the start that gives, with the best constant added.
usage: minor8.py <name>"""
import sys, pickle, collections, math, itertools
from fractions import Fraction as F
name = sys.argv[1]; left = "left" in name; U = 1 << 17
rows = pickle.load(open(f"build/aa1/{name}-rows.pkl", "rb"))
kind, side, edges, _, _ = pickle.load(open(f"build/aa1/{name}.pkl", "rb"))
third = {(f, b): t for f, b, a_, b_, t in edges}
by = collections.OrderedDict()
for r in rows: by.setdefault((r[0], r[1]), []).append(r)
sys.argv = sys.argv[:2]
from minor6 import window, R
E = []
for key, v in by.items():
    a, b = v[0][9], v[0][10]; t = third[key]; upper = t[1] > b[1]
    shared, far_t = (a, t) if upper else (b, t)                 # the tallest edge runs shared..third
    S = F(b[0] - a[0], b[1] - a[1]) * U; T = F(far_t[0] - shared[0], far_t[1] - shared[1]) * U
    E.append((v, upper, a, b, shared, far_t, S, T))
res = []
for (n1, r1), (n2, r2), anchor in itertools.product(R.items(), R.items(), ("shared", "third")):
    offs = []
    for v, upper, a, b, shared, far_t, S, T in E:
        sT, sW = r1(T), r2(S - T); s = sT + sW
        lo, hi = window(v, s, upper)
        if lo > hi: continue
        an = shared if anchor == "shared" else far_t
        x0 = F(an[0], 16) * U - F(an[1], 16) * sT - F(shared[1], 16) * sW
        offs.append((float(lo - x0), float(hi - x0)))
    # the constant that the most windows hold
    ev = sorted([(l, 0) for l, h in offs] + [(h, 1) for l, h in offs]); c = top = 0; at = None
    for value, kind_ in ev:
        if kind_ == 0:
            c += 1
            if c > top: top, at = c, value
        else: c -= 1
    res.append((top, len(offs), n1, n2, anchor, at))
for r in sorted(res, reverse=True)[:10]: print(f"   {r[0]:2} of {len(E)} edges ({r[1]} with a window): tallest {r[2]}, difference {r[3]}, anchored at the {r[4]} vertex, constant {r[5]:.1f}")
