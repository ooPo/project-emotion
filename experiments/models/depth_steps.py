"""Reads the step a PS2's depth takes across a long ramp, to its last place. A ramp is a right
triangle 256 pixels wide, its right angle top left, Z of z0 at the left and bottom corners and
z0 + dz at the right, drawn through a scissor four rows high: the exact gradient is dz / 256 a
pixel, whose 10 fraction bits hold all of it, so the chain's step is 4 * dz exactly and any
shortfall is the hardware's. shortfalls(ramps) -> for each (width, height, z0, dz) in sixteenths,
the (least, most) the step can fall short by and still give every pixel the console drew."""
import sys, importlib
from fractions import Fraction
from math import floor
sys.path.insert(0, "experiments/models")
from gs_ask import *
_l = importlib.machinery.SourceFileLoader("gd", "scripts/gs-depth"); _s = importlib.util.spec_from_loader("gd", _l)
gd = importlib.util.module_from_spec(_s); _l.exec_module(gd)
CELLS = [(cx, cy) for cy in range(0, 256, 4) for cx in (0, 256)]
def triangle(cell, ramp):
    (cx, cy), (w, h, z0, dz) = cell, ramp
    x0, y0 = cx * 16 + 8, cy * 16
    return [(x0, y0, z0), (x0 + w, y0, z0 + dz), (x0, y0 + h, z0)], (cx, cy, cx + 255, cy + 3)
def step_rule(v, short):
    """scripts/gs-depth's groups of four, with the chain's step the exact one less short/1024."""
    gx, gy = gd.gradients([(x, y, (z,)) for x, y, z in v], None)
    sign = 1 if gx > 0 else -1
    chain = gd.cut(gx, 10, "zero") - sign * Fraction(short, 1024)
    fine = gd.cut(chain, 6, "zero")
    on = {3: gd.cut(fine, 4, "down"), 1: -gd.cut(fine, 4, "up"), 0: -gd.cut(2 * fine, 4, "up"), 2: 0}
    left = min(v, key=lambda p: (p[0], p[1])); start = (-(-left[0] // 16)) // 2 * 2
    def value(x, y):
        position = (x - start) % 4
        return floor(left[2] + gy * (y + Fraction(1, 2) - Fraction(left[1], 16)) * 0 + chain * (x - position + 2 - Fraction(left[0], 16)) + on[position])
    return value
def shortfalls(ramps, tries=range(-8, 40)):
    frames = [[triangle(c, r) for c, r in zip(CELLS, ramps[at:at + len(CELLS)])] for at in range(0, len(ramps), len(CELLS))]
    pixels = ask(frames, depth=True)
    out = []
    for frame, px in zip(frames, pixels):
        for v, sc in frame:
            y = sc[1]; lo = min(p[2] for p in v); hi = max(p[2] for p in v)
            xs = gi.covered([(a, b, None) for a, b, c in v], sc)[y]
            fits = [k for k in tries if all(max(lo, min(hi, step_rule(v, k)(x, y))) == px[y * 512 + x] for x in xs)]
            out.append((min(fits), max(fits)) if fits else None)
    return out
if __name__ == "__main__":
    import random
    rng = random.Random("steps")
    # A: the area a power of two, where the reciprocal is exact; dz of either sign
    ramps = [(4096, 128, rng.randrange(1 << 20), rng.getrandbits(bits)) for bits in range(16, 32) for _ in range(8)]
    ramps += [(4096, 128, (1 << 32) - 1 - rng.randrange(1 << 20), -rng.getrandbits(bits)) for bits in range(16, 32) for _ in range(8)]
    import collections
    print("power-of-two areas:", collections.Counter(shortfalls(ramps)))
    # B: the height an odd number of sixteenths, m, so the area is m * 2^12; several dz each
    for m in [int(a) for a in sys.argv[1:]]:
        ramps = [(4096, m * (1 << max(0, 8 - m.bit_length())), rng.randrange(1 << 20), rng.getrandbits(bits)) for bits in range(24, 32) for _ in range(16)]
        res = shortfalls(ramps)
        # the step falls short by ceil(4 * dz * e) or so: bound e, as a fraction of 2^-32
        lo = max(((s[0] - 1) / (4 * r[3]) * 2**32 for r, s in zip(ramps, res) if s), default=None)
        hi = min(((s[1] + 1) / (4 * r[3]) * 2**32 for r, s in zip(ramps, res) if s), default=None)
        print("m %5d (%s): unfitted %d; relative shortfall between %.3f and %.3f of 2^-32; shortfalls %s" % (m, bin(m)[2:], sum(1 for s in res if not s), lo, hi, sorted(collections.Counter(res).items(), key=lambda kv: str(kv[0]))[:12]))
