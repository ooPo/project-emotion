"""Asks a PS2 (areas.py) for 144 areas in each of the 256 buckets (an area's top 9 bits), as
areas of 24 bits (23 for the last 16): 48 a tenth of the way in, 48 about the centre and 48 a tenth from the end,
so that each bucket's slope and offset can be read (table.py).
usage: scan-all.py [first bucket] [last bucket]"""
import sys, random
sys.path.insert(0, "experiments/2026-12-03/depth-reciprocal")
from areas import measure
def pairs_for(top, each=48):
    rng = random.Random(f"scan {top}"); out = []
    bits = 15 if top < 0x1f0 else 14  # The last buckets as areas of 23 bits: few of 24 are a width times a height
    for low, high in ((.05, .15), (.45, .55), (.85, .95)):
        found = set(); least = (top << bits) + int(low * (1 << bits)); most = (top << bits) + int(high * (1 << bits))
        while len(found) < each:
            w = rng.randrange(2048, 4096); h = rng.randrange(least, most) // w; d = w * h
            if 16 <= h <= 4096 and least <= d < most and d != (top << bits) + (1 << bits - 1): found.add((w, h))
        out += sorted(found)
    return out
if __name__ == "__main__":
    first = int(sys.argv[1], 0) if len(sys.argv) > 1 else 256; last = int(sys.argv[2], 0) if len(sys.argv) > 2 else 511
    for top in range(first, last + 1, 7):
        pairs = [p for t in range(top, min(top + 7, last + 1)) for p in pairs_for(t)]
        got = measure(pairs); print("buckets from %03x: %d areas, %d unsettled" % (top, len(got), sum(1 for v in got.values() if v is None)), flush=True)
