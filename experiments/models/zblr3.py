import importlib.machinery, importlib.util, sys
from fractions import Fraction
sys.dont_write_bytecode = True
l = importlib.machinery.SourceFileLoader("gd", "scripts/gs-depth"); s = importlib.util.spec_from_loader("gd", l)
d = importlib.util.module_from_spec(s); l.exec_module(d)
c = d.colour
for suite in sys.argv[1:]:
    cmds, ans = c.load(suite)
    for band, (v, sc) in enumerate(c.triangles(cmds)):
        if c.middle_on_left(v): v = [(16 - p[0], p[1], p[2]) for p in v]
        gx, gy = c.exact_gradients(v, 0)
        area = abs(c.doubled_area(v))
        g40x, g40y = d.gradients(v, 40)
        print(f"{suite} band {band}: area {area} = 2^{area.bit_length()-1}+, odd part {area >> (area & -area).bit_length()-1}, gx {gx} gy {gy}, cut10 x {d.cut(g40x,10,'zero')*1024} y {d.cut(g40y,10,'zero')*1024}  exact cut10 x {d.cut(gx,10,'zero')*1024} y {d.cut(gy,10,'zero')*1024}")
