"""Every area whose 32-bit reciprocal is known to be the one just under 1/d or the one just
over: the setup table's 256 centres (docs/hardware/tables/gs-setup-reciprocal.csv), the areas
of experiments/models/depth-multiplier.py and depth-multiplier-sweep.py (build/gs-ask), and
the three ramps the kept depth suites still get wrong. points() gives (d, over, fraction),
the fraction being how far 1/d sits above the one just under, in the 32nd bit. Run, it
prints how many a plain threshold on the fraction gets, and the band where both happen.
usage: points.py"""
import csv, pickle
from fractions import Fraction as F
from math import floor
def fraction(d):
    shift = 31 + d.bit_length(); exact = F(1 << shift, d); return float(exact - floor(exact))
def error(R, shift, d): return float((1 - F(R * d, 1 << shift)) * (1 << 32))
def points():
    out = []
    lines = [l for l in open("docs/hardware/tables/gs-setup-reciprocal.csv") if not l.startswith("#")]
    for row in csv.DictReader(lines):
        out.append((int(row["centre_top_10_bits"]), not int(row["under"]), "table"))
    sweep = pickle.load(open("build/gs-ask/depth-multiplier-sweep.pkl", "rb"))
    areas = [(w * h, upper) for (w, h), (upper, lower) in sweep.items()]
    areas += [(m * h, r) for (m, h), r in pickle.load(open("build/gs-ask/depth-multiplier.pkl", "rb")).items()]
    for d, (low, high) in areas:
        shift = 31 + d.bit_length(); under = (1 << shift) // d
        fits = [low - 1e-6 <= error(R, shift, d) <= high + 1e-6 for R in (under, under + 1)]
        if fits[0] != fits[1]:
            out.append((d, fits[1], "ramps"))
    out += [(4001 * 224, False, "suite"), (3996 * 96, True, "suite"), (5538 * 112, False, "suite")]
    return [(d, over, fraction(d), source) for d, over, source in out if fraction(d) > 0]
if __name__ == "__main__":
    pts = points(); print(len(pts), "areas")
    best = max(((sum((f >= t / 1000) == over for d, over, f, s in pts), t / 1000) for t in range(1001)))
    print("best threshold on the fraction: over from %.3f, %d right" % (best[1], best[0]))
    print("least fraction that is over: %.3f; greatest that is under: %.3f" % (min(f for d, o, f, s in pts if o), max(f for d, o, f, s in pts if not o)))
    for source in ("table", "ramps", "suite"):
        some = [p for p in pts if p[3] == source]
        print(f"  {source}: {len(some)}, over from {min((f for d, o, f, s in some if o), default=1):.3f}, under to {max((f for d, o, f, s in some if not o), default=0):.3f}")
