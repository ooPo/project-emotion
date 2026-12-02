"""As whole10.py, by the triangle's shape instead: taller than wide or wider than tall, and
whether the edge is the one that spans it that way (the tallest of a tall triangle, the widest
of a wide one).  usage: whole11.py <name>"""
import sys, collections
sys.argv = sys.argv[:2]
from whole import *
tot = collections.Counter(); new = collections.Counter(); old = collections.Counter(); cache = {}
for ti, i, x, y, p, o, tall, wide in pixels:
    frame, cell, a, b, c = tris[ti]; u, v = ((a, b), (b, c), (c, a))[i]
    if (ti, i) not in cache: cache[(ti, i)] = setup(u, v, o, {}, (a, b, c))
    e = cache[(ti, i)]
    ex, ey = v[0] - u[0], v[1] - u[1]; major = max(abs(ex), abs(ey))
    inside = (ex * (y * 16 - u[1]) - ey * (x * 16 - u[0])) * o
    height = max(q[1] for q in (a, b, c)) - min(q[1] for q in (a, b, c)); width = max(q[0] for q in (a, b, c)) - min(q[0] for q in (a, b, c))
    shape = "tall" if height >= width else "wide"
    spans = tall if shape == "tall" else wide
    key = (shape, "spanning" if spans else "other", "steep" if e["steep"] else "shallow", "tallest" if tall else "", "widest" if wide else "")
    tot[key] += 1; new[key] += cover(e, x, y) == p; old[key] += (2048 * major + 128 * inside) // (16 * major) == p
for k in sorted(tot): print(f"{' '.join(k):44} stepper {100 * new[k] / tot[k]:5.1f}%  distance {100 * old[k] / tot[k]:5.1f}%  of {tot[k]}")
