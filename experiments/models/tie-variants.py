import importlib.machinery, importlib.util, sys
sys.dont_write_bytecode = True
l = importlib.machinery.SourceFileLoader("ci", "scripts/gs-interpolation"); s = importlib.util.spec_from_loader("ci", l)
c = importlib.util.module_from_spec(s); l.exec_module(c)
orig = c.middle_on_left
def desc(v):
    top, middle, bottom = sorted(v, key=lambda p: (p[1], -p[0]))
    return ((bottom[0]-top[0])*(middle[1]-top[1]) - (bottom[1]-top[1])*(middle[0]-top[0])) > 0
def noflat(v):
    ys = sorted(p[1] for p in v)
    return False if ys[0] == ys[1] or ys[1] == ys[2] else orig(v)
flat_top = lambda v: sorted(p[1] for p in v)[0] == sorted(p[1] for p in v)[1]
for name in c.SUITES:
    cmds, _ = c.load(name)
    tris = c.triangles(cmds)
    ft = sum(flat_top(v) for v, _ in tris)
    line = f"{name:28} flat-top {ft:4}/{len(tris):<4}"
    for label, f in (("now", orig), ("desc", desc), ("noflat", noflat)):
        c.middle_on_left = f
        r, t = c.score(name, c.block_model)
        line += f" {label} {100*r/t:6.2f}%"
    print(line, flush=True)
