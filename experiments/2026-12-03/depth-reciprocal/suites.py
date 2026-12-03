"""For each triangle of a kept depth suite that goes through the 32-bit reciprocal: which of
the two, the one under 1/d or the one over, the console's pixels want (by
experiments/models/depth-products.py's rule with each), against what the model (model.py)
and plain rounding give. The areas so decided are kept in build/gs-ask/depth-suite-areas.pkl,
for table.py to count with the rest.
usage: suites.py <suite>..."""
import sys, importlib
from fractions import Fraction
sys.path.insert(0, "experiments/models"); sys.path.insert(0, "experiments/2026-12-03/depth-reciprocal")
fit = importlib.import_module("depth-suite-fit"); dp = fit.dp; gi = fit.gi
import model, pickle, pathlib
KEPT = pathlib.Path("build/gs-ask/depth-suite-areas.pkl")
decided = pickle.load(open(KEPT, "rb")) if KEPT.exists() else {}
for name in sys.argv[1:]:
    found, px = fit.ramps(name); tally = {"model right": 0, "rounding right": 0, "decided": 0}
    for v, sc in found:
        lo, hi = min(p[2] for p in v), max(p[2] for p in v)
        cover = gi.covered([(a, b, None) for a, b, c in v], sc)
        def wrong(ax, ay): return sum(1 for y, xs in cover.items() for x in xs if max(lo, min(hi, fit.value(v, ax, ay, x, y))) != px[y * 512 + x])
        d = abs((v[1][0] - v[0][0]) * (v[2][1] - v[0][1]) - (v[2][0] - v[0][0]) * (v[1][1] - v[0][1]))
        if d == 0: continue
        shift = 31 + d.bit_length(); under = (1 << shift) // d; counts = []
        for add in (0, 1):
            dp.rounded = lambda d_, bits=32, add=add: Fraction(under + add, 1 << shift)
            counts.append(wrong(dp.step_x(v), fit.step_y(v)))
        if counts[0] == counts[1] or min(counts) != 0: continue
        over = counts[1] == 0; want = under + over; tally["decided"] += 1; decided[d] = over
        m = model.reciprocal(d) == want; r = ((1 << shift) + d // 2) // d == want
        tally["model right"] += m; tally["rounding right"] += r
        if not m or not r:
            print("  %s d %x frac %.3f console %s: model %s, rounding %s (%d pixels)" % (name, d, float(Fraction(1 << shift, d) % 1), "over" if over else "under", "right" if m else "WRONG", "right" if r else "wrong", max(counts)))
    print(name, tally)
pickle.dump(decided, open(KEPT, "wb"))
