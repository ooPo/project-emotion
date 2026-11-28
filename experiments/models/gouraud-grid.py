"""Where the GS's 8-pixel blocks start, measured: triangles whose long left edge slants down to
the left by d pixels over their height, coloured x less the left vertex's x exactly, so that the
blocks show; for each, the block start (mod 8) and the anchor row that make the measured rule
fit best, beside where the rule itself puts them."""
import sys
from fractions import Fraction
from math import floor
sys.path.insert(0, "experiments/models")
from gs_ask import *
def rule_with(v, channel, start, bottom_row):
    gx, gy = gi.measured_gradients(v, channel)
    gxb, gyb = gi.toward_zero(gx, 10), gi.toward_zero(gy, 10)
    gxp, gyp = gi.toward_zero(gx, 4), gi.toward_zero(gy, 4)
    left = min(v, key=lambda p: (p[0], p[1]))
    def value(x, y):
        row = y // 2 * 2 + bottom_row
        block, inside = divmod(x - start, 8)
        anchor = left[2][channel] + gxb * (start + 2 - Fraction(left[0], 16)) + gyb * (row - Fraction(left[1], 16))
        return floor(anchor + 8 * block * gxb + (inside - 2) * gxp + (y - row) * gyp)
    return value
def best_start(v, sc, pixels, channel=0):
    rows = gi.covered(v, sc); out = []
    for start in range(8):
        for br in (0, 1):
            r = rule_with(v, channel, start, br)
            bad = sum(1 for y, xs in rows.items() for x in xs if r(x, y) != ((pixels[y * 512 + x] >> (8 * channel)) & 255))
            out.append((bad, start, br))
    return sorted(out)[:3], sum(len(xs) for xs in rows.values())
if __name__ == "__main__":
    frames = []; meta = []
    for L in (8, 9):
        for h in (24,):
            frame = []
            for i, d in enumerate(range(0, 32)):
                ox, oy = (i % 8) * 64, (i // 8) * 32 + (0 if h <= 24 else 0)
                top = (L + d + ox, 2 + oy); bot = (L + ox, 2 + h + oy); mid = (L + 44 + ox, 2 + 17 + oy)
                tri = [(x * 16, y * 16, (x - L - ox, 200 - (x - L - ox), 0)) for x, y in (top, mid, bot)]
                frame.append((tri, (ox, oy, ox + 63, oy + 31)))
                meta.append((L, d))
            frames.append(frame)
    px = ask(frames)
    k = 0
    for fi, frame in enumerate(frames):
        for v, sc in frame:
            L, d = meta[k]; k += 1
            v = list(v)
            top = min(v, key=lambda p: (p[1], p[0]))
            ruled = (-(-top[0] // 16)) // 2 * 2 % 8
            best, n = best_start(v, sc, px[fi])
            print("left x %d, top %2d right of it (slope %.2f a row): rule's start %d; best fits (wrong, start, anchor on bottom row): %s of %d" % (L, d, d / 24, ruled, best, n))
