"""Reads each bucket's slope and offset from the areas asked (areas.py, scan-all.py). The model:
depth's 32-bit reciprocal of d is the one over 1/d where 1/d's fraction in the 32nd bit is at
least t + s * p + p^4 / (32 m^5), p the area's place in its bucket from -1/2 to 1/2, m the
bucket's centre as a fraction from 1/2 to 1, s the whole number of last places the console's
line falls by across the bucket less the true 2^22 / m^2 (so -f or 1 - f, f that number's
fraction), and t the bucket's own offset, the likeliest under a scatter of 0.03; at the centre itself it is the setup table's entry.
For each bucket with 80 areas or more: which whole number, the t that gets the most areas,
and how many. With `write`, writes build/gs-ask/depth-buckets.csv (bucket, up, t).
usage: table.py [write] [nobow]"""
import sys, collections, pickle, pathlib
from fractions import Fraction as F
from math import floor, erf, log
BOW = "nobow" not in sys.argv
def load():
    k = pickle.load(open("build/gs-ask/depth-areas.pkl", "rb")); by = collections.defaultdict(dict)
    areas = {w * h: v for (w, h), v in k.items() if v is not None}
    suites = pathlib.Path("build/gs-ask/depth-suite-areas.pkl")  # The kept suites' own triangles (suites.py)
    if suites.exists(): areas.update(pickle.load(open(suites, "rb")))
    for d, over in areas.items():
        n = d.bit_length()
        if n < 10 or d % (1 << n - 9) == 1 << (n - 10): continue  # Too short, or a centre
        shift = 31 + n; by[d >> (n - 9)][F(d, 1 << n)] = (float(F(1 << shift, d) % 1), (d % (1 << n - 9)) / (1 << n - 9) - .5, over)
    return {top: list(v.values()) for top, v in by.items()}
NOISE = 0.03  # The scatter left about a bucket's line, in last places: what the rule doesn't know
def fit(top, pts):
    """((areas right, up, t, least t, most t), (areas right the other way, ...), B's fraction):
    t is the likeliest offset if the scatter is normal, NOISE wide, which doesn't jump between
    offsets that happen to get as many areas; least and most are where it is within a tenth
    as likely."""
    m = F(2 * top + 1, 1024); B = F(1 << 22) / m ** 2; f = float(B % 1); bow = 1 / (32 * float(m) ** 5) if BOW else 0
    out = []
    for up in (0, 1):
        marks = [(fr - (up - f) * p - bow * p ** 4, o) for fr, p, o in pts]
        def likelihood(t):
            total = 0.0
            for mk, o in marks:
                chance = 0.5 * (1 + erf((mk - t) / (NOISE * 2 ** 0.5)))
                total += log(max(1e-9, chance if o else 1 - chance))
            return total
        scored = [(likelihood(t / 1000), t / 1000) for t in range(200, 701, 2)]
        best = max(scored); near = [t for l, t in scored if l >= best[0] - log(10)]
        good = sum((mk >= best[1]) == o for mk, o in marks)
        out.append((best[0], good, up, best[1], min(near), max(near)))
    out.sort(reverse=True)
    return out[0][1:], out[1][1:], f
if __name__ == "__main__":
    rows = []; total = right = 0
    for top, pts in sorted(load().items()):
        if len(pts) < 80: continue
        (good, up, t, lo, hi), (other, *_), f = fit(top, pts)
        rows.append((top, up, t)); total += len(pts); right += good
        print("bucket %03x: %s (the other gets %3d), t %.3f (%.3f..%.3f), %3d of %3d; B's fraction %.3f" % (top, "up  " if up else "down", other, t, lo, hi, good, len(pts), f))
    print(len(rows), "buckets;", right, "of", total, "areas")
    if "write" in sys.argv:
        open("build/gs-ask/depth-buckets.csv", "w").write("bucket,up,t\n" + "".join("%d,%d,%.3f\n" % r for r in rows))
