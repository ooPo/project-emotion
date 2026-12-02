"""Whole triangles' shallow tallest edges under a plain line: which end it runs through and how
its slope is rounded, scored on the pixels laid to such edges.  usage: whole12.py <name>"""
import sys, collections, math, itertools
from fractions import Fraction as F
sys.argv = sys.argv[:2]
from whole import *
R = {"to0": lambda x: int(abs(x)) * (1 if x >= 0 else -1), "near": lambda x: int(abs(x) + F(1, 2)) * (1 if x >= 0 else -1), "down": math.floor, "up": math.ceil}
res = collections.Counter(); n = 0
for ti, i, x, y, p, o, tall, wide in pixels:
    frame, cell, a, b, c = tris[ti]; es = ((a, b), (b, c), (c, a)); u, v = es[i]; t = es[(i + 1) % 3][1]
    ex, ey = v[0] - u[0], v[1] - u[1]
    if not tall or abs(ey) >= abs(ex): continue
    n += 1
    top = ex * o > 0                                   # the inside is below
    S = F(ey, ex) * U
    lower, upper = (u, v) if u[1] > v[1] else (v, u)
    ends = {"inner": lower if top else upper, "outer": upper if top else lower,
            "far from third": max((u, v), key=lambda q: abs(q[0] - t[0])), "near third": min((u, v), key=lambda q: abs(q[0] - t[0])),
            "left": min(u, v), "right": max(u, v)}
    for (an, q), (rn, r) in itertools.product(ends.items(), R.items()):
        s = r(S); yy = F(q[1], 16) * U + (x - F(q[0], 16)) * s
        cov = ((2048 * (y + 1) - math.ceil(yy / 64)) >> 4) if top else ((math.floor(yy / 64) - 2048 * (y - 1)) >> 4)
        res[(an, rn)] += max(0, min(128, cov)) == p
print(n, "pixels")
for k, v in sorted(res.items(), key=lambda z: -z[1])[:10]: print("   ", k, v)
