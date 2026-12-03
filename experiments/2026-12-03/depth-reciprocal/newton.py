"""Whether depth's 32-bit reciprocal is the setup table's entry refined by Newton's steps: for
each area of points.py that isn't a bucket's centre, the entry T for its bucket (the one just
under 1/c or just over, as the table says), R1 = T(2 - dT) (the tangent line the setup
reciprocal is), R2 = R1(2 - dR1), each worked exactly, and where R2 and 1/d sit in the 32nd
bit against which of the two the console takes. Prints how many areas R2 cut down, and R2
rounded, get right, against 1/d itself cut and rounded.
usage: newton.py [-v]"""
import sys, csv
from fractions import Fraction as F
from math import floor
sys.path.insert(0, "experiments/2026-12-03/depth-reciprocal")
from points import points
UNDER = {}
for row in csv.DictReader(l for l in open("docs/hardware/tables/gs-setup-reciprocal.csv") if not l.startswith("#")):
    UNDER[int(row["centre_top_10_bits"])] = int(row["under"])
def entry(d):
    """(T, c): the table's entry for d's bucket as an exact fraction, and the centre."""
    n = d.bit_length()
    if n <= 9: c = F(2 * d + 1, 2); top = (2 * d + 1) << (9 - n)
    else:
        l = n - 9; c = F((d >> l << l) + (1 << l - 1)); top = (d >> l << 1) | 1
    if c.denominator == 1 and int(c) & (int(c) - 1) == 0: return F(1, c), c
    shift = 31 + n; exact = F(1 << shift, 1) / c; under = floor(exact)
    if top not in UNDER: return F(1, c), c
    return F(under + (0 if UNDER[top] else 1), 1 << shift), c
if __name__ == "__main__":
    tally = {}
    for d, over, f, source in sorted(points()):
        if source == "table": continue
        T, c = entry(d); shift = 31 + d.bit_length()
        R1 = T * (2 - d * T); R2 = R1 * (2 - d * R1)
        under = (1 << shift) // d
        want = under + over
        for name, value in (("1/d cut", F(1, d)), ("1/d rounded", F(1, d) + F(1, 2 << shift)), ("R2 cut", R2), ("R2 rounded", R2 + F(1, 2 << shift)), ("R1 rounded", R1 + F(1, 2 << shift))):
            tally[name] = tally.get(name, 0) + (floor(value * (1 << shift)) == want)
        if "-v" in sys.argv:
            print("%8x %s 1/d at %.3f, R2 at %.3f, R1 at %.1f, place in bucket %+.3f" % (d, "over " if over else "under", f, float(R2 * (1 << shift) - under), float(R1 * (1 << shift) - under), float((d - c) / c * 512)))
    print(tally, "of", sum(1 for p in points() if p[3] != "table"))
