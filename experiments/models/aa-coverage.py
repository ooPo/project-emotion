"""How AA1 works a line's coverage out, away from its ends: frames of 512 lines (aa_ends.py),
and for every pixel at least 2 from either end along the line's longer axis, candidate rules
for coverage from the pixel's distance across the line, n / (16 M) of a pixel, n being the
edge function at the pixel's centre and M the line's longer side, both in sixteenths.
Usage: aa-coverage.py [frames]"""
import sys, importlib, collections
from fractions import Fraction
from math import floor
sys.path.insert(0, "experiments/models")
ae = importlib.import_module("aa_ends"); dp = importlib.import_module("depth-products")
def samples(frames):
    """(n, M, coverage drawn) for every interior pixel a line drew or should have, the console's."""
    out = []
    for f in range(frames):
        lines = ae.make(seed="aa ends" if f == 0 else "aa ends %d" % f); con = ae.ask(lines)
        for ((x0, y0), (x1, y1)), cell in zip(lines, con):
            ex, ey = x1 - x0, y1 - y0; steep = abs(ey) >= abs(ex); M = abs(ey) if steep else abs(ex)
            if M < 5 * 16: continue
            lo, hi = sorted((y0, y1) if steep else (x0, x1))
            for major in range(-(-lo // 16) + 2, hi // 16 - 1):
                for minor in range(16):
                    px, py = (minor, major) if steep else (major, minor)
                    n = abs(ex * (py * 16 - y0) - ey * (px * 16 - x0))
                    if n < 16 * M: out.append((n, M, cell[py][px]))
    return out
RULES = {
    "128 - 128 d, cut down (as now)": lambda n, M: (2048 * M - 128 * n) // (16 * M),
    "127 - 128 d cut down": lambda n, M: 127 - (128 * n) // (16 * M),
    "128 - 128 d cut up": lambda n, M: 128 - -(-(128 * n) // (16 * M)),
}
for k in (7, 8, 9, 10, 11, 12, 14, 16):
    RULES["127 - (n 2^%d through the reciprocal of M) cut to 7 bits" % k] = lambda n, M, k=k: 127 - (dp.through_tangent(n << k, 16 * M) >> (k - 7))
    RULES["128 - that, cut up, at 2^%d" % k] = lambda n, M, k=k: 128 - -(-dp.through_tangent(n << k, 16 * M) >> (k - 7))
RULES["127 - (n through the reciprocal of M, to 11 bits) >> 4"] = lambda n, M: 127 - (dp.through_tangent(n << 7, M) >> 4)
if __name__ == "__main__":
    data = samples(int(sys.argv[1]) if len(sys.argv) > 1 else 4); print(len(data), "pixels")
    for name, rule in RULES.items():
        off = collections.Counter(c - max(rule(n, M), 0) for n, M, c in data)
        print("%-62s %6d right; console less rule: %s" % (name, off[0], dict(sorted(off.items()))))
