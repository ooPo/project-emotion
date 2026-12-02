"""A shallow edge that's its triangle's tallest (ask.py's `shallowtall`): its fringe pixels
where the triangle is at least six rows thick, as rows (frame, band, x, py, p, emulator, a, b,
third) in build/aa1/<name>-tall.pkl; and how the distance rule and the stepped rule for other
shallow edges do on them.  usage: tall.py <name>"""
import pickle, sys, collections
from fractions import Fraction as F
name = sys.argv[1]
kind, side, edges, P, E = pickle.load(open(f"build/aa1/{name}.pkl", "rb"))
top = side == "left"; W = 512; rows = []
sys.argv = [sys.argv[0], "tri"]
from whole import setup, cover
res = collections.Counter(); n = 0; okd = oks = 0
for frame, band, a, b, t in edges:
    area = (b[0] - a[0]) * (t[1] - a[1]) - (t[0] - a[0]) * (b[1] - a[1]); o = 1 if area > 0 else -1
    e = setup(a, b, o, {}, (a, b, t))
    other = (t, b) if abs(t[0] - a[0]) < abs(t[0] - b[0]) else (t, a)        # the long other edge
    for x in range(8, 504):
        ye = F(a[1]) + F(b[1] - a[1]) * (x * 16 - a[0]) / (b[0] - a[0])
        yo = F(other[0][1]) + F(other[1][1] - other[0][1]) * (x * 16 - other[0][0]) / (other[1][0] - other[0][0])
        if abs(yo - ye) < 6 * 16: continue
        if top: py = int((ye - F(1, 10**9)) // 16); d = (ye - py * 16) / 16
        else: py = int(-((-ye) // 16)); d = (py * 16 - ye) / 16
        p = P[frame][py * W + x] >> 24; em = E[frame][py * W + x] >> 24
        rows.append((frame, band, x, py, p, em, a, b, t)); n += 1
        dist = 128 - int(128 * d) - (0 if (128 * d).denominator == 1 else 1)
        res[p - dist] += 1; okd += p == dist; oks += cover(e, x, py) == p
print(n, "pixels; console less distance:", sorted(res.items()), "; distance", okd, "stepped", oks)
pickle.dump(rows, open(f"build/aa1/{name}-tall.pkl", "wb"))
