"""The point where depth's reciprocal turns from under to over, close to one area: asks a PS2
(near.py) for every measurable area within `radius` of each `d` given, and prints the range
the threshold on 1/d's fraction can lie in on each side of d (greatest under to least over),
with the areas that sit on the wrong side of the best threshold.
usage: local.py <radius> <d>..."""
import sys
sys.path.insert(0, "experiments/2026-12-03/depth-reciprocal")
from near import pairs_near
from areas import measure, Fraction, floor
def frac(d):
    shift = 31 + d.bit_length(); return float(Fraction(1 << shift, d) % 1)
def side(points):
    if not points: return "none"
    best = max((sum((f >= t / 500) == o for f, o in points), t / 500) for t in range(501))
    unders = [f for f, o in points if not o]; overs = [f for f, o in points if o]
    return "%3d areas: under to %.3f, over from %.3f; best %.3f misses %d" % (len(points), max(unders, default=0), min(overs, default=1), best[1], len(points) - best[0])
if __name__ == "__main__":
    radius = int(sys.argv[1])
    for text in sys.argv[2:]:
        d0 = int(text, 0); pairs = pairs_near(d0, radius); got = measure(list(pairs.values()))
        below = [(frac(d), got[p]) for d, p in pairs.items() if d < d0]; above = [(frac(d), got[p]) for d, p in pairs.items() if d > d0]
        at = ("at it: frac %.3f %s" % (frac(d0), "over" if got[pairs[d0]] else "under")) if d0 in pairs else ""
        print("%x  below %s | above %s | %s" % (d0, side(below), side(above), at))
