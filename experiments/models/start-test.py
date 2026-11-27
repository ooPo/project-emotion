import importlib.machinery, importlib.util, sys
from fractions import Fraction
from math import floor
sys.dont_write_bytecode = True
l = importlib.machinery.SourceFileLoader("ci", "scripts/gs-interpolation"); s = importlib.util.spec_from_loader("ci", l)
c = importlib.util.module_from_spec(s); l.exec_module(c)
orig = c.block_rule
def block_rule_next(v, channel):
    gx, gy = c.measured_gradients(v, channel)
    gx_block, gy_block = c.toward_zero(gx, 10), c.toward_zero(gy, 10)
    gx_pixel, gy_pixel = c.toward_zero(gx, 4), c.toward_zero(gy, 4)
    top = min(v, key=lambda p: (p[1], p[0])); left = min(v, key=lambda p: (p[0], p[1]))
    start = (top[0] // 16 + 1) // 2 * 2  # The next whole pixel above, then down to an even one
    def value(x, y):
        row = y // 2 * 2 + (0 if left is top else 1)
        block, inside = divmod(x - start, 8)
        anchor = (left[2][channel] + gx_block * (start + 2 - Fraction(left[0], 16)) + gy_block * (row - Fraction(left[1], 16)))
        return anchor + 8 * block * gx_block + (inside - 2) * gx_pixel + (y - row) * gy_pixel
    return value
results = {}
for label, rule in (("up to whole (now)", orig), ("next whole above", block_rule_next)):
    c.block_rule = rule
    tr = tt = 0; lines = []
    for name in c.SUITES + ["bottom-left-ramps"]:
        r, t = c.score(name, c.block_model); tr += r; tt += t
        lines.append(f"{name} {100*r/t:.2f}")
    results[label] = lines
    print(f"{label:20} all {100*tr/tt:.3f}%", flush=True)
for a, b in zip(*results.values()):
    if a != b: print("  ", a, "->", b.split()[-1])

def block_model_split(v, rows, channel):
    if c.middle_on_left(v):
        m = [(16 - p[0], p[1], p[2]) for p in v]
        rule = block_rule_next(m, channel)
        return lambda x, y: floor(rule(1 - x, y))
    rule = orig(v, channel)
    return lambda x, y: floor(rule(x, y))
tr = tt = 0; changed = []
for name in c.SUITES + ["bottom-left-ramps"]:
    c.block_rule = orig
    r0, t0 = c.score(name, c.block_model)
    r, t = c.score(name, block_model_split); tr += r; tt += t
    if r != r0: changed.append(f"{name} {100*r0/t0:.2f} -> {100*r/t:.2f}")
print(f"split: all {100*tr/tt:.3f}%"); print("\n".join(changed))
