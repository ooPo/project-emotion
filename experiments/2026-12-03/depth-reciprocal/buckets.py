"""For each bucket (an area's top 9 bits) with 150 or more areas asked (areas.py), the straight
line that best splits its areas' reciprocals into under and over: threshold = a + b * place,
place from 0 at the bucket's start to 1 at its end, how many areas it gets, and the bucket as a
fraction m from 1/2 to 1.
usage: buckets.py"""
import sys, collections
sys.path.insert(0, "experiments/2026-12-03/depth-reciprocal")
from ramp import load
by = collections.defaultdict(list)
for d, n, f, over, pos, m in load(): by[d >> (n - 9)].append((pos, f, over))
for top, pts in sorted(by.items()):
    if len(pts) < 150: continue
    best = max((sum((f >= a / 100 + b / 100 * p) == o for p, f, o in pts), a / 100, b / 100) for a in range(20, 60) for b in range(-20, 80))
    print("bucket %03x m %.4f 1-m %.3f 1/m-1 %.3f: threshold %.2f + %.2f * place gets %d of %d" % (top, (top + .5) / 512, 1 - (top + .5) / 512, 512 / (top + .5) - 1, best[1], best[2], best[0], len(pts)))
