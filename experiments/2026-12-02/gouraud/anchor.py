"""Whether the anchor's products are cut: the measured rule's last misses all have its value
within 1/1024 of a whole number, on the side a shorter step from the leftmost vertex would
put right. Scores the rule with the anchor's two products, the 10-bit gradients times the
distances from the leftmost vertex, cut toward zero to `bits` below the point: each alone
("x", "y"), each of the two ("each") or their sum ("sum").
usage: anchor.py [suite ...]"""
import importlib.machinery, importlib.util, sys
from fractions import Fraction
from math import floor
sys.dont_write_bytecode = True
_l = importlib.machinery.SourceFileLoader("gi", "scripts/gs-interpolation"); _s = importlib.util.spec_from_loader("gi", _l)
gi = importlib.util.module_from_spec(_s); _l.exec_module(gi)
tz = gi.toward_zero

def rule(v, channel, mirrored, how, bits):
    gx, gy = gi.measured_gradients(v, channel)
    gxb, gyb = tz(gx, 10), tz(gy, 10); gxp, gyp = tz(gx, 4), tz(gy, 4)
    top = min(v, key=lambda p: (p[1], p[0])); left = min(v, key=lambda p: (p[0], p[1]))
    first = left[0] // 16 + 1
    if left[0] % 16 == 0 and not mirrored:
        if any(left[0] // 16 in xs for xs in gi.covered(v, (0, 0, 4095, 4095)).values()): first = left[0] // 16
    start = first // 2 * 2
    def value(x, y):
        row = y // 2 * 2 + (0 if left is top else 1)
        block, inside = divmod(x - start, 8)
        px = gxb * (start + 2 - Fraction(left[0], 16)); py = gyb * (row - Fraction(left[1], 16))
        if how in ("x", "each"): px = tz(px, bits)
        if how in ("y", "each"): py = tz(py, bits)
        if how == "parity":  # x cut; y away from zero from an even row of pixels, toward zero from an odd
            px = tz(px, 10)
            py = tz(py, 10) if (left[1] // 16) % 2 else -tz(-py, 10) if py * 1024 == floor(py * 1024) else Fraction(floor(py * 1024) + (1 if py > 0 else 0), 1024)
        elif how[0] == "X":  # The x product cut to 10 bits, and the y product rounded another way
            from math import ceil
            px = tz(px, 10); scaled = py * 2**bits
            py = Fraction({"Xfloor": floor(scaled), "Xceil": ceil(scaled), "Xaway": -tz(-scaled, 0) if scaled == floor(scaled) else (ceil(scaled) if scaled > 0 else floor(scaled)),
                           "Xround": floor(scaled + Fraction(1, 2))}[how], 2**bits)
        both = tz(px + py, bits) if how == "sum" else px + py
        return left[2][channel] + both + 8 * block * gxb + (inside - 2) * gxp + (y - row) * gyp
    return value

def model(v, channel, how, bits):
    if gi.middle_on_left(v):
        r = rule([(16 - p[0], p[1], p[2]) for p in v], channel, True, how, bits)
        return lambda x, y: floor(r(1 - x, y))
    r = rule(v, channel, False, how, bits)
    return lambda x, y: floor(r(x, y))

VARIANTS = [("none", 0)] + [(how, bits) for how in ("x", "y", "each", "sum") for bits in (10, 8, 6, 4)]
if "--pick" in sys.argv:  # The rule as it was, the x product cut, and the y product away from zero too
    sys.argv.remove("--pick")
    VARIANTS = [("none", 0), ("Xaway", 10), ("parity", 10)]
elif "--y" in sys.argv:
    sys.argv.remove("--y")
    VARIANTS = [("x", 10)] + [(how, bits) for how in ("Xfloor", "Xceil", "Xaway", "Xround") for bits in (10, 11, 12, 14)]
totals = {k: 0 for k in VARIANTS}
for name in sys.argv[1:] or gi.SUITES:
    commands, answers = gi.load(name); final = {}
    for v, sc in gi.triangles(commands):
        for y, xs in gi.covered(v, sc).items():
            for x in xs: final[(x, y)] = v
    line = []
    for how, bits in VARIANTS:
        built = {}; off = 0
        for (x, y), v in final.items():
            for ch in range(3):
                k = (id(v), ch)
                if k not in built: built[k] = model(v, ch, how, bits)
                off += max(0, min(255, built[k](x, y))) != (answers[y * gi.WIDTH + x] >> (8 * ch)) & 0xFF
        totals[(how, bits)] += off; line.append(f"{how}{bits}:{off}")
    print(f"{name:26}", " ".join(line), flush=True)
print("all", " ".join(f"{h}{b}:{n}" for (h, b), n in totals.items()))
