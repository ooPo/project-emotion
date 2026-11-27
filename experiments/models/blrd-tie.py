import importlib.machinery, importlib.util, sys
from math import floor
sys.dont_write_bytecode = True
l = importlib.machinery.SourceFileLoader("ci", "scripts/gs-interpolation"); s = importlib.util.spec_from_loader("ci", l)
c = importlib.util.module_from_spec(s); l.exec_module(c)
for suite in sys.argv[1:]:
    cmds, ans = c.load(suite)
    for band, (v, sc) in enumerate(c.triangles(cmds)):
        rows = c.covered(v, sc)
        m = [(16 - p[0], p[1], p[2]) for p in v]
        mir = c.block_rule(m, 0, True); plain = c.block_rule(v, 0)
        lo = min(p[2][0] for p in v); hi = max(p[2][0] for p in v)
        n = a = b = 0
        for y, xs in rows.items():
            for x in xs:
                want = ans[y * 512 + x] & 0xFF
                a += want == max(lo, min(hi, floor(mir(1 - x, y))))
                b += want == max(lo, min(hi, floor(plain(x, y))))
                n += 1
        print(f"{suite} band {band}: mirrored {100*a/n:6.2f}%  unmirrored {100*b/n:6.2f}%  ({n})")
