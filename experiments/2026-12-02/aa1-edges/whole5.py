"""The plain distance rule (128 less 128 times the distance, rounded down) on whole.py's
pixels, for comparison with the stepper's rule.  usage: whole5.py <name>"""
import sys
sys.argv = sys.argv[:2]
from whole import *
ok = 0; near = 0
for ti, i, x, y, p, o, tall, wide in pixels:
    frame, cell, a, b, c = tris[ti]; u, v = ((a, b), (b, c), (c, a))[i]
    ex, ey = v[0] - u[0], v[1] - u[1]; major = max(abs(ex), abs(ey))
    inside = (ex * (y * 16 - u[1]) - ey * (x * 16 - u[0])) * o
    got = (2048 * major + 128 * inside) // (16 * major)
    ok += got == p; near += abs(got - p) <= 1
print("distance rule:", ok, "of", len(pixels), "; within one:", near)
