"""Whether the setup table's 256 under-or-overs come from a short stored reciprocal A of the
centre c refined by one Newton step, A(2 - cA), which falls short of 1/c by the square of A's
own error: for A of k significant bits, cut, rounded or cut up, how well one threshold on
(1/c's fraction in the 32nd bit, less what the step lost) splits under from over. Prints, for
each k and rounding, the areas the best threshold gets and the gap or overlap between the
greatest 'under' and the least 'over'.
usage: short-entry.py"""
import csv
from fractions import Fraction as F
from math import floor, ceil
rows = [(int(r["centre_top_10_bits"]), int(r["under"])) for r in csv.DictReader(l for l in open("docs/hardware/tables/gs-setup-reciprocal.csv") if not l.startswith("#"))]
def stored(c, k, mode):
    """1/c, c of 10 bits, to k significant bits."""
    scale = 1 << (k + 9); exact = F(scale, c)
    return F({"cut": floor(exact), "rounded": floor(exact + F(1, 2)), "up": ceil(exact)}[mode], scale)
for mode in ("cut", "rounded", "up"):
    for k in range(8, 26):
        marks = []
        for c, under in rows:
            A = stored(c, k, mode); R = A * (2 - c * A)
            marks.append((float(R * (1 << 41) - floor(F(1 << 41, c))), under))
        unders = [m for m, u in marks if u]; overs = [m for m, u in marks if not u]
        best = max(sum((m < t) == bool(u) for m, u in marks) for t in [m for m, u in marks] + [9])
        print(f"{mode:8} {k:2} bits: best threshold gets {best} of 256; greatest under {max(unders):+.3f}, least over {min(overs):+.3f}")
