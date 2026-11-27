import importlib.machinery, importlib.util, sys, collections
sys.dont_write_bytecode = True
l = importlib.machinery.SourceFileLoader("gd", "scripts/gs-depth"); s = importlib.util.spec_from_loader("gd", l)
d = importlib.util.module_from_spec(s); l.exec_module(d)
c = d.colour
suite = sys.argv[1] if len(sys.argv) > 1 else "z-bottom-left-ramps"
cmds, ans = c.load(suite)
for band, (v, sc) in enumerate(c.triangles(cmds)):
    m = d.fours()(v)
    rows = c.covered(v, sc)
    lo = min(p[2][0] for p in v); hi = max(p[2][0] for p in v)
    bad = collections.Counter(); n = 0; uncovered = 0; signs = collections.Counter()
    for y, xs in rows.items():
        for x in xs:
            got = ans[y*512+x]; want = max(lo, min(hi, m(x, y)))
            n += 1
            if got != want:
                bad[y - band*32] += 1; signs[got - want] += 1
    print(f"band {band}: {sum(bad.values())}/{n} off, by {dict(signs)}, mirrored {c.middle_on_left(v)}, v {[(p[0]/16,p[1]/16,p[2][0]) for p in v]}")
    if bad: print("   rows:", dict(sorted(bad.items())))
