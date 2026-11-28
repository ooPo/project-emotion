"""For each ramp of a z-step or z-two-edge suite in gs-probe: how far the chain's steps across
and down are from experiments/models/depth-products.py's rule, found by trying whole numbers
of their last place around it against the console's pixels."""
import sys, gzip, struct, collections, importlib
from fractions import Fraction
from math import floor
sys.path.insert(0, "experiments/models")
from gs_ask import gp, gi
dp = importlib.import_module("depth-products")
gd = importlib.import_module("depth_steps").gd
def ramps(name):
    commands = gzip.decompress((gp.RESULTS / f"{name}.cmd.gz").read_bytes())
    raw = gzip.decompress((gp.RESULTS / f"{name}.out.gz").read_bytes()); px = struct.unpack(f"<{len(raw) // 4}I", raw)
    words = struct.unpack(f"<{(len(commands) - 8) // 8}Q", commands[8:]); out = []; queue = []; sc = None; i = 0
    while i < len(words) and words[i] != 0:
        if words[i] == 2: i += 5; continue
        r, v = words[i + 1], words[i + 2]; i += 3
        if r == 0x40: sc = (v & 0x7FF, (v >> 32) & 0x7FF, (v >> 16) & 0x7FF, (v >> 48) & 0x7FF)
        if r == 0x00: queue = []
        if r == 0x05:
            queue.append((v & 0xFFFF, (v >> 16) & 0xFFFF, v >> 32))
            if len(queue) == 3: out.append((queue, sc)); queue = []
    return out, px
def step_y(v):
    """The rule's step down: the same products with the edges' widths."""
    t = [(y, -x, z) for x, y, z in v]          # turn the triangle so down becomes across
    return dp.step_x(t)
def value(v, kx, ky, x, y):
    fine = gd.cut(Fraction(kx, 1024), 6, "zero")
    on = {3: gd.cut(fine, 4, "down"), 1: -gd.cut(fine, 4, "up"), 0: -gd.cut(2 * fine, 4, "up"), 2: 0}
    left = min(v, key=lambda p: (p[0], p[1])); top = min(v, key=lambda p: (p[1], p[0]))
    start = (-(-left[0] // 16)) // 2 * 2; row = y // 2 * 2 + (0 if left is top else 1); position = (x - start) % 4
    return floor(left[2] + Fraction(kx, 1024) * (x - position + 2 - Fraction(left[0], 16)) + Fraction(ky, 1024) * (row - Fraction(left[1], 16)) + on[position] + (y - row) * gd.cut(Fraction(ky, 1024), 4, "zero"))
if __name__ == "__main__":
    name = sys.argv[1]; found, px = ramps(name); tally = collections.Counter(); shown = 0
    for v, sc in found:
        kx, ky = dp.step_x(v), step_y(v)
        lo, hi = min(p[2] for p in v), max(p[2] for p in v)
        cover = gi.covered([(a, b, None) for a, b, c in v], sc)
        def wrong(ax, ay): return sum(1 for y, xs in cover.items() for x in xs if max(lo, min(hi, value(v, ax, ay, x, y))) != px[y * 512 + x])
        if wrong(kx, ky) == 0: tally["as the rule"] += 1; continue
        fits = [(a, b) for a in range(-3, 4) for b in range(-3, 4) if wrong(kx + a, ky + b) == 0]
        key = "across %+d, down %+d" % min(fits, key=lambda f: abs(f[0]) + abs(f[1])) if fits else "nothing near"
        tally[key] += 1
        if shown < 8 and not fits:
            shown += 1; print("  nothing near:", [(x % 4096, y, z) for x, y, z in v], "rule", kx, ky, "wrong", wrong(kx, ky))
    print(name, dict(tally.most_common()))
