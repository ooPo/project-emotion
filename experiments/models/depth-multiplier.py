"""How far the number depth multiplies a Z difference by is from exact, area by area: ramps 256
pixels wide and m sixteenths tall (times a power of two), with dz a multiple of 2^16 so that only
its upper half is at work, and the relative error that every one of 64 such ramps agrees to.
Kept in build/gs-ask/depth-multiplier.pkl as {m: (least, most)} in units of 2^-32."""
import sys, random, pickle, pathlib
sys.path.insert(0, "experiments/models")
from depth_steps import *
KEPT = pathlib.Path("build/gs-ask/depth-multiplier.pkl")
def measure(ms, per=64, w=4096):
    kept = pickle.load(open(KEPT, "rb")) if KEPT.exists() else {}
    todo = [m for m in ms if (m, w) not in kept]
    rng = random.Random("multiplier"); ramps = []
    for m in todo:
        h = m << max(0, 7 - m.bit_length())
        ramps += [(w, h, rng.randrange(1 << 12), (rng.randrange(1 << 11, 1 << 15)) << 16) for _ in range(per)]
    res = shortfalls(ramps, tries=range(-12, 13)) if ramps else []
    for i, m in enumerate(todo):
        lo, hi = Fraction(-100), Fraction(100)
        for (w_, h, z0, dz), s in zip(ramps[i * per:(i + 1) * per], res[i * per:(i + 1) * per]):
            if not s: continue
            K = Fraction(16384 * dz, w_)
            # floor(K) - s[1] <= K (1 - e) < floor(K) - s[0] + 1
            hi = min(hi, (1 - Fraction(floor(K) - s[1]) / K) * 2**32); lo = max(lo, (1 - Fraction(floor(K) - s[0] + 1) / K) * 2**32)
        kept[(m, w)] = (float(lo), float(hi))
    pickle.dump(kept, open(KEPT, "wb"))
    return {m: kept[(m, w)] for m in ms}
if __name__ == "__main__":
    ms = [int(a) for a in sys.argv[1:]] or list(range(1, 64, 2)) + list(range(513, 576, 2)) + list(range(1025, 1056, 2)) + list(range(2049, 2064, 2))
    for m, (lo, hi) in measure(ms).items():
        print("%5d %14s  short by %7.3f .. %7.3f of 2^-32;  2^k/m's fraction at the 32nd bit %.3f, 36th %.3f, 40th %.3f, 44th %.3f" % (
            (m, bin(m)[2:], lo, hi) + tuple((1 << n + m.bit_length() - 1) / m % 1 for n in (32, 36, 40, 44))))
