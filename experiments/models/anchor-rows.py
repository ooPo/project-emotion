import importlib.machinery, importlib.util, sys, collections
from fractions import Fraction
from math import floor
sys.dont_write_bytecode = True
l = importlib.machinery.SourceFileLoader("d", "scripts/gs-depth"); s = importlib.util.spec_from_loader("d", l)
d = importlib.util.module_from_spec(s); l.exec_module(d)
c = d.colour
name = sys.argv[1] if len(sys.argv) > 1 else "z-gouraud-triangles"
cmds, ans = c.load(name)
final = {}
tris = c.triangles(cmds)
for v, sc in tris:
    rows = c.covered(v, sc)
    for y, xs in rows.items():
        for x in xs: final[(x, y)] = id(v)
shown = 0
for v, sc in tris:
    mir = c.middle_on_left(v)
    vv = [(16 - p[0], p[1], p[2]) for p in v] if mir else v
    top = min(vv, key=lambda p: (p[1], p[0])); left = min(vv, key=lambda p: (p[0], p[1]))
    if left is top: continue
    gx, gy = d.gradients(vv, 40)
    gxc, gyc = d.cut(gx, 10, "zero"), d.cut(gy, 10, "zero"); gyr = d.cut(gy, 4, "zero")
    on = {3: d.cut(gx, 4, "down"), 1: -d.cut(gx, 4, "up"), 0: -d.cut(2 * gx, 4, "up"), 2: 0}
    start = -(-top[0] // 16) // 2 * 2
    rows = c.covered(v, sc)
    bounds = collections.OrderedDict()
    misses = 0
    for y in sorted(rows):
        for x in rows[y]:
            if final[(x, y)] != id(v): continue
            xx = 1 - x if mir else x
            row = y // 2 * 2 + 1
            pos = (xx - start) % 4
            model = (left[2][0] + gxc * (xx - pos + 2 - Fraction(left[0], 16)) + gyc * (row - Fraction(left[1], 16)) + on[pos] + (y - row) * gyr)
            lo_hi = bounds.setdefault(y // 2, [Fraction(-9), Fraction(9)])
            a = ans[y * 512 + x]
            lo_hi[0] = max(lo_hi[0], a - model); lo_hi[1] = min(lo_hi[1], a + 1 - model)
            misses += floor(model) != a
    if misses == 0: continue
    print(f"triangle (mirrored {mir}) vertices {[(p[0]/16, p[1]/16, p[2][0]) for p in vv]} gy {float(gy):.4f} gx {float(gx):.4f}")
    for pair, (lo, hi) in bounds.items():
        print(f"   rows {2*pair},{2*pair+1}: anchor off by [{float(lo):+.4f}, {float(hi):+.4f})")
    shown += 1
    if shown >= 4: break
