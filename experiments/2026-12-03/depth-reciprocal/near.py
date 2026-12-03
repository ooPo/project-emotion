"""Asks a PS2 (areas.py) for depth's reciprocal of every area within `radius` of `d` that is a
width from 2048 to 4095 times a height from 16 to 4096, and prints each: its distance from d,
1/d's fraction in the 32nd bit, and whether the console's reciprocal is the one over or under.
usage: near.py <d> <radius>"""
import sys
sys.path.insert(0, "experiments/2026-12-03/depth-reciprocal")
from areas import measure, Fraction, floor
def pairs_near(d0, radius):
    out = {}
    for d in range(d0 - radius, d0 + radius + 1):
        for w in range(2048, 4096):
            if d % w == 0 and 16 <= d // w <= 4096: out[d] = (w, d // w); break
    return out
if __name__ == "__main__":
    d0, radius = int(sys.argv[1], 0), int(sys.argv[2], 0)
    pairs = pairs_near(d0, radius); got = measure(list(pairs.values()))
    for d, p in sorted(pairs.items()):
        shift = 31 + d.bit_length(); exact = Fraction(1 << shift, d)
        print("%+7d  %x  frac %.3f  %s" % (d - d0, d, float(exact - floor(exact)), "OVER" if got[p] else "under"))
