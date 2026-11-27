import importlib.machinery, importlib.util, sys
from fractions import Fraction
from math import floor
sys.dont_write_bytecode = True
l = importlib.machinery.SourceFileLoader("d", "scripts/gs-depth"); s = importlib.util.spec_from_loader("d", l)
d = importlib.util.module_from_spec(s); l.exec_module(d)
c = d.colour
def fours_ref(pick):
    def rule(v):
        gx, gy = d.gradients(v, 40)
        gxc, gyc = d.cut(gx, 10, "zero"), d.cut(gy, 10, "zero")
        gyr = d.cut(gy, 4, "zero")
        on = {3: d.cut(gx, 4, "down"), 1: -d.cut(gx, 4, "up"), 0: -d.cut(2 * gx, 4, "up"), 2: 0}
        top = min(v, key=lambda p: (p[1], p[0])); left = min(v, key=lambda p: (p[0], p[1]))
        ref = pick(v, top, left)
        start = -(-top[0] // 16) // 2 * 2
        def value(x, y):
            row = y // 2 * 2 + (0 if left is top else 1)
            pos = (x - start) % 4
            anchor = (ref[2][0] + gxc * (x - pos + 2 - Fraction(ref[0], 16)) + gyc * (row - Fraction(ref[1], 16)))
            return anchor + on[pos] + (y - row) * gyr
        return value
    def model(v):
        if c.middle_on_left(v):
            m = [(16 - p[0], p[1], p[2]) for p in v]; f = rule(m); return lambda x, y: floor(f(1 - x, y))
        f = rule(v); return lambda x, y: floor(f(x, y))
    return model
picks = {
    "leftmost": lambda v, t, l: l,
    "top": lambda v, t, l: t,
    "bottom": lambda v, t, l: max(v, key=lambda p: (p[1], p[0])),
    "first sent": lambda v, t, l: v[0],
}
for label, pick in picks.items():
    line = f"{label:12}"
    for name in ["z-gouraud-triangles", "z-invariance", "z-bent-left-ramps", "z-ramps"]:
        r, tt = d.score(name, fours_ref(pick)); line += f" {name[2:]} {100 * r / tt:6.2f}%"
    print(line, flush=True)
