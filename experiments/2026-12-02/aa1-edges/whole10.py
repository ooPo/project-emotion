"""The stepper's rule and the plain distance rule side by side on whole triangles, by whether
the edge is its triangle's tallest and how it lies.  usage: whole10.py <name>"""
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
    key = ("tallest" if tall else "other", "steep" if e["steep"] else "shallow")
    tot[key] += 1; new[key] += cover(e, x, y) == p; old[key] += (2048 * major + 128 * inside) // (16 * major) == p
for k in sorted(tot): print(k, "stepper", new[k], "distance", old[k], "of", tot[k])
