"""The ramps of a depth suite whose step across is off experiments/models/depth-products.py's
rule on the console, with what the rule made the step from: the doubled area, each product's
exact value in the step's last place (1/1024), and the step the console's pixels want.
usage: zoff.py <suite>..."""
import sys, importlib
from fractions import Fraction
sys.path.insert(0, "experiments/models")
fit = importlib.import_module("depth-suite-fit"); dp = fit.dp; gi = fit.gi
for name in sys.argv[1:]:
    found, px = fit.ramps(name)
    for v, sc in found:
        kx, ky = dp.step_x(v), fit.step_y(v)
        lo, hi = min(p[2] for p in v), max(p[2] for p in v)
        cover = gi.covered([(a, b, None) for a, b, c in v], sc)
        def wrong(ax, ay): return sum(1 for y, xs in cover.items() for x in xs if max(lo, min(hi, fit.value(v, ax, ay, x, y))) != px[y * 512 + x])
        if wrong(kx, ky) == 0: continue
        fits = [(a, b) for a in range(-3, 4) for b in range(-3, 4) if wrong(kx + a, ky + b) == 0]
        print(name, [(x, y, z) for x, y, z in v], "rule", kx, ky, "fits", fits[:6], "wrong", wrong(kx, ky))
        if hasattr(dp, "explain"): print("   ", dp.explain(v))
