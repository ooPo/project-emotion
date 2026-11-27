import importlib.machinery, importlib.util, sys
from fractions import Fraction
from math import floor
sys.dont_write_bytecode = True
l = importlib.machinery.SourceFileLoader("ci", "scripts/gs-interpolation"); s = importlib.util.spec_from_loader("ci", l)
c = importlib.util.module_from_spec(s); l.exec_module(c)
cmds, ans = c.load("bottom-left-ramps-down")
for band in (int(a) for a in (sys.argv[1:] or ["3"])):
    v, sc = c.triangles(cmds)[band]
    m = [(16 - p[0], p[1], p[2]) for p in v]
    rule = c.block_rule(m, 0, True)
    gx, gy = c.measured_gradients(m, 0)
    print(f"band {band}: gy {float(gy):.4f}, gy cut 10 {float(c.toward_zero(gy,10)):.4f}, cut 4 {float(c.toward_zero(gy,4)):.4f}")
    rows = c.covered(v, sc)
    for pair in sorted({y // 2 for y in rows}):
        out = []
        for y in (pair * 2, pair * 2 + 1):
            if y not in rows: continue
            lo, hi = Fraction(-9), Fraction(9)
            for x in rows[y]:
                val = rule(1 - x, y); a = ans[y * 512 + x] & 0xFF
                lo = max(lo, a - val); hi = min(hi, a + 1 - val)
            out.append(f"row {y}: [{float(lo):+.4f},{float(hi):+.4f})")
        print("   " + "   ".join(out))
