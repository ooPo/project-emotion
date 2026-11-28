"""How much of colour's and fog's fraction the GS keeps into the fog blend, from fog-alone.py's
triangles: each kept to 0 to 10 bits below the point, in (F * C + (256 - F) * FOGCOL) >> 8."""
import sys, importlib, collections
from fractions import Fraction
from math import floor
sys.path.insert(0, "experiments/models")
from gs_ask import *
fa = importlib.import_module("fog-alone")
def fractional(v, ch):
    """Colour's block rule with its fraction left on, mirrored as block_model mirrors."""
    if gi.middle_on_left(v):
        rule = gi.block_rule([(16 - p[0], p[1], p[2]) for p in v], ch, True)
        return lambda x, y: rule(1 - x, y)
    return gi.block_rule(v, ch)
def samples(vary):
    frames = fa.make("fog alone " + vary, 6, vary)
    pixels = ask(frames, fog=0 if vary == "fog" else 0xFFFFFF)
    out = []
    for frame, px in zip(frames, pixels):
        for v, sc in frame:
            v = list(v)
            for ch in ((3,) if vary == "fog" else (0, 1, 2)):
                rule = fractional(v, ch); lo = min(p[2][ch] for p in v); hi = max(p[2][ch] for p in v)
                for y, xs in gi.covered(v, sc).items():
                    for x in xs:
                        out.append((max(Fraction(lo), min(Fraction(hi), rule(x, y))), (px[y * 512 + x] >> (0 if vary == "fog" else 8 * ch)) & 255, hi))
    return out
if __name__ == "__main__":
    for vary in ("fog", "colour"):
        rows = samples(vary)
        for bits in range(0, 11):
            one = 1 << bits; good = 0
            for value, got, hi in rows:
                q = floor(value * one)                       # the value with `bits` of fraction
                if vary == "fog": want = (q * 255) // (256 * one)
                else: want = (255 * q + 255 * one) // (256 * one)
                good += want == got
            print("%s kept to %2d bits: %d of %d (%.2f%%)" % (vary, bits, good, len(rows), 100 * good / len(rows)))
