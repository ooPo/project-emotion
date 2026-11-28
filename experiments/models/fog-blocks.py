"""Colour's block rule with blocks of another width, anchored at another place, scored on
fog-alone.py's triangles (fog alone varying, and colour alone with fog on) and on gs-probe's fog
suite: with fog on a PS2 steps colour and fog in blocks 4 wide."""
import sys, importlib, collections
from fractions import Fraction
from math import floor
sys.path.insert(0, "experiments/models")
from gs_ask import *
fa = importlib.import_module("fog-alone")
def rule_of(v, channel, width, anchor_at, mirrored=False):
    gx, gy = gi.measured_gradients(v, channel)
    gx_block, gy_block = gi.toward_zero(gx, 10), gi.toward_zero(gy, 10)
    gx_pixel, gy_pixel = gi.toward_zero(gx, 4), gi.toward_zero(gy, 4)
    top = min(v, key=lambda p: (p[1], p[0])); left = min(v, key=lambda p: (p[0], p[1]))
    first = left[0] // 16 + 1
    if left[0] % 16 == 0 and not mirrored:
        if any(left[0] // 16 in xs for xs in gi.covered(v, (0, 0, 4095, 4095)).values()): first = left[0] // 16
    start = first // 2 * 2
    def value(x, y):
        row = y // 2 * 2 + (0 if left is top else 1)
        block, inside = divmod(x - start, width)
        anchor = left[2][channel] + gx_block * (start + anchor_at - Fraction(left[0], 16)) + gy_block * (row - Fraction(left[1], 16))
        return anchor + width * block * gx_block + (inside - anchor_at) * gx_pixel + (y - row) * gy_pixel
    return value
def model(width, anchor_at):
    def build(v, rows, channel):
        if gi.middle_on_left(v):
            rule = rule_of([(16 - p[0], p[1], p[2]) for p in v], channel, width, anchor_at, True)
            return lambda x, y: floor(rule(1 - x, y))
        rule = rule_of(v, channel, width, anchor_at)
        return lambda x, y: floor(rule(x, y))
    return build
def score(vary, build):
    frames = fa.make("fog alone " + vary, 6, vary)
    pixels = ask(frames, fog=0 if vary == "fog" else 0xFFFFFF)
    good = total = 0
    for frame, px in zip(frames, pixels):
        for v, sc in frame:
            v = list(v)
            for ch in ((3,) if vary == "fog" else (0, 1, 2)):
                rule = build(v, None, ch); lo = min(p[2][ch] for p in v); hi = max(p[2][ch] for p in v)
                for y, xs in gi.covered(v, sc).items():
                    for x in xs:
                        want = max(lo, min(hi, rule(x, y)))
                        if vary == "fog": want = want * 255 >> 8
                        good += want == ((px[y * 512 + x] >> (0 if vary == "fog" else 8 * ch)) & 255); total += 1
    return good, total
if __name__ == "__main__":
    for width, anchor_at in ((8, 2), (4, 2), (4, 1), (4, 0), (4, 3), (2, 0), (2, 1)):
        a = score("fog", model(width, anchor_at)); b = score("colour", model(width, anchor_at))
        print("blocks %d wide anchored at %d: fog alone %d of %d (%.2f%%), colour alone %d of %d (%.2f%%)" % (width, anchor_at, a[0], a[1], 100 * a[0] / a[1], b[0], b[1], 100 * b[0] / b[1]), flush=True)
