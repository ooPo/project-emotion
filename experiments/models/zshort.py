import importlib.machinery, importlib.util, sys
from fractions import Fraction
sys.dont_write_bytecode = True
l = importlib.machinery.SourceFileLoader("gd", "scripts/gs-depth"); s = importlib.util.spec_from_loader("gd", l)
d = importlib.util.module_from_spec(s); l.exec_module(d)
c = d.colour
orig = d.gradients
exact = lambda v, b: c.exact_gradients(v, 0)
suites = sys.argv[1:] or (d.SUITES + ["z-bottom-left-ramps", "z-bottom-left-ramps-down", "z-bottom-left-ramps-vertical"])
for name in suites:
    cmds, ans = c.load(name)
    final = {}
    tris = c.triangles(cmds)
    for i, (v, sc) in enumerate(tris):
        for y, xs in c.covered(v, sc).items():
            for x in xs: final[(x, y)] = i
    for i, (v, sc) in enumerate(tris):
        px = [k for k, j in final.items() if j == i]
        if not px: continue
        lo = min(p[2][0] for p in v); hi = max(p[2][0] for p in v)
        sc_ = []
        for g in (orig, exact):
            d.gradients = g; m = d.fours()(v)
            sc_.append(sum(max(lo, min(hi, m(x, y))) == ans[y*512+x] for x, y in px))
        if sc_[0] != sc_[1]:
            mv = [(16 - p[0], p[1], p[2]) for p in v] if c.middle_on_left(v) else v
            gx, gy = c.exact_gradients(mv, 0)
            print(f"{name:26} {i:3} {'SHORT' if sc_[0] > sc_[1] else 'EXACT'} {sc_[0]:5}/{sc_[1]:5} of {len(px):5} area {abs(c.doubled_area(v))} sign {1 if c.doubled_area(mv)>0 else -1} mir {int(c.middle_on_left(v))} gx {gx} gy {gy}")
d.gradients = orig
