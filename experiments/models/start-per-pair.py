import importlib.machinery, importlib.util, sys
from fractions import Fraction
from math import floor
sys.dont_write_bytecode = True
l = importlib.machinery.SourceFileLoader("d", "scripts/gs-depth"); s = importlib.util.spec_from_loader("d", l)
d = importlib.util.module_from_spec(s); l.exec_module(d)
c = d.colour
def model_of(how):
    def build(v, scissor_rows):
        mir = c.middle_on_left(v)
        vv = [(16 - p[0], p[1], p[2]) for p in v] if mir else v
        gx, gy = d.gradients(vv, 40)
        gxc, gyc = d.cut(gx, 10, "zero"), d.cut(gy, 10, "zero"); gyr = d.cut(gy, 4, "zero")
        on = {3: d.cut(gx, 4, "down"), 1: -d.cut(gx, 4, "up"), 0: -d.cut(2 * gx, 4, "up"), 2: 0}
        top = min(vv, key=lambda p: (p[1], p[0])); left = min(vv, key=lambda p: (p[0], p[1]))
        start_top = -(-top[0] // 16) // 2 * 2
        # The leftmost covered pixel of each pair, unclipped, in the possibly mirrored pixels.
        firsts = {}
        for y, xs in scissor_rows.items():
            for x in xs:
                xx = 1 - x if mir else x
                firsts[y // 2] = min(firsts.get(y // 2, 10**9), xx)
        def value(x, y):
            xx = 1 - x if mir else x
            row = y // 2 * 2 + (0 if left is top else 1)
            if how == "top": start = start_top
            elif how == "pair floor": start = firsts[y // 2] // 2 * 2
            elif how == "pair mod 4 from top": start = start_top + ((firsts[y // 2] - start_top) // 4) * 4
            pos = (xx - start) % 4
            anchor = (left[2][0] + gxc * (xx - pos + 2 - Fraction(left[0], 16)) + gyc * (row - Fraction(left[1], 16)))
            return floor(anchor + on[pos] + (y - row) * gyr)
        return value
    return build
def score(name, build):
    cmds, ans = c.load(name)
    final = {}; rowsets = {}
    for v, sc in c.triangles(cmds):
        full = c.covered(v, (0, 0, 2047, 2047))  # unclipped, for each pair's left edge
        rows = c.covered(v, sc)
        rowsets[id(v)] = (v, full)
        for y, xs in rows.items():
            for x in xs: final[(x, y)] = id(v)
    built = {}; right = 0
    for (x, y), key in final.items():
        v, full = rowsets[key]
        if key not in built: built[key] = build(v, full)
        low = min(p[2][0] for p in v); high = max(p[2][0] for p in v)
        right += max(low, min(high, built[key](x, y))) == ans[y * 512 + x]
    return 100 * right / len(final)
for how in ("top", "pair floor"):
    print(how, [f"{n[2:]} {score(n, model_of(how)):.2f}%" for n in ["z-gouraud-triangles", "z-invariance", "z-bent-left-ramps", "z-slanted-ramps"]], flush=True)
