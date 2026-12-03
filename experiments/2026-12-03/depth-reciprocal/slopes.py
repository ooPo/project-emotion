"""Each scanned bucket's areas (areas.py) against a line with a whole-number slope: the
reciprocal R falls by B = 2^22 / m^2 last places across a bucket whose centre is m (from 1/2
to 1), and the console's looks to fall by a whole number. For the whole numbers either side of
B, the best centre offset t (R = round-down(1/d - (B' - B) * (place - 1/2) + 1 - t)) and how
many areas it gets, with B's fraction.
usage: slopes.py"""
import sys, collections
from fractions import Fraction as F
from math import floor
sys.path.insert(0, "experiments/2026-12-03/depth-reciprocal")
from ramp import load
by = collections.defaultdict(list)
for d, n, f, over, pos, m in load(): by[d >> (n - 9)].append((pos, f, over))
for top, pts in sorted(by.items()):
    if len(pts) < 150: continue
    B = F(1 << 22) / F(2 * top + 1, 1024) ** 2; line = "bucket %03x B %.3f:" % (top, float(B))
    for whole in (floor(B) - 1, floor(B), floor(B) + 1, floor(B) + 2):
        slope = float(whole - B)
        best = max((sum((f >= t / 200 + slope * (p - .5)) == o for p, f, o in pts), t / 200) for t in range(40, 160))
        line += "  %+d: %3d (t %.3f)" % (whole - floor(B), best[0], best[1])
    print(line, "of", len(pts))
