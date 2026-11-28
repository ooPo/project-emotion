"""The relative error of what depth multiplies each half of a Z difference by, for consecutive
areas: ramps `w` sixteenths wide and 128 tall (area w * 128), 64 with dz a multiple of 2^16 (the
upper half alone) and 64 with dz under 2^16 (the lower), and the range of error every ramp of
each kind agrees to, in parts in 2^32. Kept in build/gs-ask/depth-multiplier-sweep.pkl."""
import sys, random, pickle, pathlib
sys.path.insert(0, "experiments/models")
from depth_steps import *
KEPT = pathlib.Path("build/gs-ask/depth-multiplier-sweep.pkl")
def error_of(ramps, res):
    lo, hi = Fraction(-10**6), Fraction(10**6)
    for (w, h, z0, dz), s in zip(ramps, res):
        if not s: continue
        K = Fraction(16384 * dz, w)
        hi = min(hi, (1 - Fraction(floor(K) - s[1]) / K) * 2**32); lo = max(lo, (1 - Fraction(floor(K) - s[0] + 1) / K) * 2**32)
    return float(lo), float(hi)
def sweep(widths, per=64, h=128):
    kept = pickle.load(open(KEPT, "rb")) if KEPT.exists() else {}
    todo = [w for w in widths if (w, h) not in kept]
    rng = random.Random("multiplier sweep"); upper = []; lower = []
    for w in todo:
        upper += [(w, h, rng.randrange(1 << 12), rng.randrange(1 << 11, 1 << 15) << 16) for _ in range(per)]
        lower += [(w, h, rng.randrange(1 << 12), rng.randrange(1 << 13, 1 << 16)) for _ in range(per)]
    if todo:
        ru = shortfalls(upper, tries=range(-12, 13)); rl = shortfalls(lower, tries=range(-4, 5))
        for i, w in enumerate(todo):
            kept[(w, h)] = (error_of(upper[i * per:(i + 1) * per], ru[i * per:(i + 1) * per]), error_of(lower[i * per:(i + 1) * per], rl[i * per:(i + 1) * per]))
        pickle.dump(kept, open(KEPT, "wb"))
    return {w: kept[(w, h)] for w in widths}
if __name__ == "__main__":
    widths = [int(a) for a in sys.argv[1:]] or list(range(3990, 4022))
    for w, (up, low) in sweep(widths).items():
        d = w * 128; l = d.bit_length() - 9; c = (d >> l << l) + (1 << l - 1); x = Fraction(d - c, c)
        print("w %5d (area's place in its bucket %+.3f): upper half short by %8.3f .. %8.3f; lower by %10.1f .. %10.1f; a tangent line would be short by %10.1f, a parabola by %8.3f" % (
            w, float(x * 512), up[0], up[1], low[0], low[1], float(x * x * 2**32), float(x ** 3 * 2**32)), flush=True)
