import importlib.machinery, importlib.util, sys
from fractions import Fraction
sys.dont_write_bytecode = True
l = importlib.machinery.SourceFileLoader("gd", "scripts/gs-depth"); s = importlib.util.spec_from_loader("gd", l)
d = importlib.util.module_from_spec(s); l.exec_module(d)
c = d.colour
cmds, ans = c.load("z-bottom-left-ramps")
tris = c.triangles(cmds)
for band in map(int, sys.argv[1].split(",")):
    v, sc = tris[band]; m = d.fours()(v); ex = c.exact_model(v, None, 0)
    rows = c.covered(v, sc)
    for yy in map(int, sys.argv[2].split(",")):
        y = band*32 + yy; xs = rows[y]
        steps_c = [x for x in xs[1:] if ans[y*512+x] != ans[y*512+x-1]]
        steps_m = [x for x in xs[1:] if m(x,y) != m(x-1,y)]
        steps_e = [x for x in xs[1:] if ex(x,y) != ex(x-1,y)]
        print(f"band {band} row {yy} x {xs[0]}..{xs[-1]}")
        print("  console", steps_c); print("  model  ", steps_m); print("  exact  ", steps_e)
