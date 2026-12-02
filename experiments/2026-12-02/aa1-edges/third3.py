"""The `minorthird3` set: each edge's start (even rows on the line, the slope cut toward 0)
less the true line, under the near third vertex and the far one, and from the two what a
pixel across and a row down each add.  usage: third3.py <name>"""
import sys, pickle, collections
from fractions import Fraction as F
name = sys.argv[1]; left = "left" in name; U = 1 << 17
rows = pickle.load(open(f"build/aa1/{name}-rows.pkl", "rb"))
kind, side, edges, _, _ = pickle.load(open(f"build/aa1/{name}.pkl", "rb"))
third = {(f, b): t for f, b, a_, b_, t in edges}
by = collections.OrderedDict()
for r in rows: by.setdefault((r[0], r[1]), []).append(r)
def in64(s): return -((-s) // 64) * 64 if left else (s // 64) * 64
got = {}
for key, v in by.items():
    a, b = v[0][9], v[0][10]; t = third[key]
    S = F(b[0] - a[0], b[1] - a[1]) * U; s = int(abs(S)) * (1 if S >= 0 else -1)
    ev = []
    for frame, band, y, px, d, p, e, inner, outer, a_, b_ in v:
        base = (y >> 1) * 2 * s + (y & 1) * in64(s)
        if left: A = 2048 * (px + 1) - 16 * p; l, h = (A - 16) * 64 + 1 - base, A * 64 - base
        else: A = 16 * p + 2048 * (px - 1); l, h = A * 64 - base, (A + 16) * 64 - 1 - base
        ev.append((l, 0)); ev.append((h, 1))
    ev.sort(); c = top = 0; lo = hi = None
    for value, k in ev:
        if k == 0:
            c += 1
            if c > top: top, lo, hi = c, value, None
        else:
            if c == top and hi is None: hi = value
            c -= 1
    x0 = F(a[0], 16) * U - F(a[1], 16) * S
    w = (float(lo - x0), float(hi - x0)) if left else (float(x0 - hi), float(x0 - lo))
    got[key] = (w, len(v) - top, float(S), float(S - s) if left else float(s - S), b[1] - a[1], b[0] - a[0], abs(F(t[0] - a[0], 16)), F(a[1] - t[1], 16))
for (f, b), (w, miss, S, cut, dy, dx, across, up) in got.items():
    if b % 2: continue
    w2, miss2, *_, across2, up2 = got[(f, b + 1)]
    mid, mid2 = (w[0] + w[1]) / 2, (w2[0] + w2[1]) / 2
    eps = (mid2 - mid) / float(across2 - across)
    print(f"dy {dy:5} dx {dx:5} slope {S:10.2f} cut {cut:+.3f}: near [{w[0]:6.1f},{w[1]:6.1f}]{'*' * miss} far [{w2[0]:6.1f},{w2[1]:6.1f}]{'*' * miss2}  a pixel across adds {eps:+.4f}; less that and the cut's {float(up) * cut:+7.1f} down: {mid - eps * float(across) - float(up) * cut:+6.1f}")
