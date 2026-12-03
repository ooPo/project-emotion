"""Each scanned bucket's areas (areas.py) against a cubic about the bucket's centre: with the
slope the whole number slopes.py finds, the centre offset t, and the shortfalls q of the
square's coefficient and u of the cube's (in last places at a bucket's length), that get the
most areas; against the true coefficients C = 2^13 / m^3 and D = 2^4 / m^4.
usage: curves.py"""
import sys, collections
from fractions import Fraction as F
from math import floor
sys.path.insert(0, "experiments/2026-12-03/depth-reciprocal")
from ramp import load
by = collections.defaultdict(list)
for d, n, f, over, pos, m in load(): by[d >> (n - 9)].append((pos - .5, f, over))
for top, pts in sorted(by.items()):
    if len(pts) < 150: continue
    m = F(2 * top + 1, 1024); B = F(1 << 22) / m ** 2; C = float(F(1 << 13) / m ** 3); D = float(16 / m ** 4)
    fits = []
    for whole in (floor(B), floor(B) + 1):
        slope = float(whole - B)
        for q in range(-12, 13):
            for u in range(-8, 9):
                marks = sorted((f - slope * p - q / 10 * p * p - u / 4 * p ** 3, o) for p, f, o in pts)
                # The best cut of the sorted marks into under below, over above
                good = sum(1 for mk, o in marks if o); best = (good, 0.0)
                for i, (mk, o) in enumerate(marks):
                    good += (0 if o else 1) - (1 if o else 0)
                    if good > best[0]: best = (good, mk)
                fits.append((best[0], whole - floor(B), q / 10, u / 4, best[1]))
    fits.sort(reverse=True); g, w, q, u, t = fits[0]
    ties = [f for f in fits if f[0] >= g - 1]
    print("bucket %03x: %4d of %4d with slope %+d, q %+.1f (%+.1f..%+.1f), u %+.2f (%+.2f..%+.2f), t %.3f; frac B %.3f C %.3f D %.3f" % (
        top, g, len(pts), w, q, min(f[2] for f in ties), max(f[2] for f in ties), u, min(f[3] for f in ties), max(f[3] for f in ties), t, float(B % 1), C % 1, D % 1))
