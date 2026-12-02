"""Where the measured Gouraud rule (scripts/gs-interpolation's block_model) misses a console's
values in a suite, classed: by which way it's off, the signs of the two gradients, the pixel's
place in its block and its pair of rows, whether the triangle is mirrored, and how near the
rule's value was to a whole number.
usage: misses.py <suite> [...]"""
import collections, importlib.machinery, importlib.util, sys
from fractions import Fraction
from math import floor
sys.dont_write_bytecode = True
_l = importlib.machinery.SourceFileLoader("gi", "scripts/gs-interpolation"); _s = importlib.util.spec_from_loader("gi", _l)
gi = importlib.util.module_from_spec(_s); _l.exec_module(gi)

def raw_rule(v, channel):
    """block_model's value before the floor, and what it was built from."""
    if gi.middle_on_left(v):
        m = [(16 - p[0], p[1], p[2]) for p in v]
        rule = gi.block_rule(m, channel, True)
        return (lambda x, y: rule(1 - x, y)), True
    return gi.block_rule(v, channel), False

for name in sys.argv[1:]:
    commands, answers = gi.load(name)
    final = {}
    for v, scissor in gi.triangles(commands):
        for y, xs in gi.covered(v, scissor).items():
            for x in xs: final[(x, y)] = v
    built = {}; kinds = collections.Counter(); total = 0; shown = 0
    for (x, y), v in sorted(final.items(), key=lambda kv: (kv[0][1], kv[0][0])):
        for ch in range(3):
            key = (id(v), ch)
            if key not in built: built[key] = raw_rule(v, ch)
            rule, mirrored = built[key]
            low = min(p[2][ch] for p in v); high = max(p[2][ch] for p in v)
            value = rule(x, y); ours = max(low, min(high, floor(value)))
            theirs = (answers[y * gi.WIDTH + x] >> (8 * ch)) & 0xFF
            if ours == theirs: continue
            total += 1
            gx, gy = gi.measured_gradients(v, ch)
            left = min(v, key=lambda p: (p[0], p[1])); top = min(v, key=lambda p: (p[1], p[0]))
            frac = float(value - floor(value))
            kinds[("off", theirs - ours)] += 1
            kinds[("signs gx gy", (gx > 0) - (gx < 0), (gy > 0) - (gy < 0))] += 1
            kinds[("mirrored", mirrored)] += 1
            kinds[("left is top", left is top)] += 1
            kinds[("row in pair", y % 2)] += 1
            kinds[("fraction", "low" if frac < 0.1 else "high" if frac > 0.9 else "mid")] += 1
            kinds[("flat", "top" if sorted(p[1] for p in v)[0] == sorted(p[1] for p in v)[1] else "bottom" if sorted(p[1] for p in v)[1] == sorted(p[1] for p in v)[2] else "none")] += 1
            if shown < 12:
                shown += 1
                print(f"  ({x},{y}) ch{ch} console {theirs} rule {float(value):.4f} gx {float(gx):+.4f} gy {float(gy):+.4f} mirrored {mirrored} v {[(p[0], p[1], p[2][ch]) for p in v]}")
    print(name, total, "misses")
    for k, n in sorted(kinds.items(), key=lambda kv: str(kv[0])): print("   ", k, n)
