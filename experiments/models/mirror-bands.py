import importlib.machinery, importlib.util, sys, gzip, struct
from math import floor
sys.dont_write_bytecode = True
l = importlib.machinery.SourceFileLoader("ci", "scripts/gs-interpolation"); s = importlib.util.spec_from_loader("ci", l)
c = importlib.util.module_from_spec(s); l.exec_module(c)
cmds, ans = c.load("bottom-left-ramps")
for k, (v, sc) in enumerate(c.triangles(cmds)):
    rows = c.covered(v, sc)
    res = []
    for mirrored in (True, False):
        if mirrored:
            m = [(16 - p[0], p[1], p[2]) for p in v]; rule = c.block_rule(m, 0); f = lambda x, y: floor(rule(1 - x, y))
        else:
            rule = c.block_rule(v, 0); f = lambda x, y: floor(rule(x, y))
        right = total = 0
        for y, xs in rows.items():
            for x in xs:
                total += 1; right += max(0, min(13, f(x, y))) == (ans[y*512+x] & 0xFF)
        res.append(100 * right / total)
    top = min(v, key=lambda p: (p[1], p[0]))
    print(f"band {k}: vertices {[(p[0]/16, p[1]/16) for p in v]}  mirrored {res[0]:6.2f}%  unmirrored {res[1]:6.2f}%  middle on left {c.middle_on_left(v)}")
