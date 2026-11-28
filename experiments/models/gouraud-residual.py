"""Where the measured Gouraud rule (scripts/gs-interpolation) still misses a PS2's random
triangles: by the triangle's shape, and for the worst, the shift each pair of rows would need."""
import importlib.machinery, importlib.util, sys, collections
from fractions import Fraction
from math import floor
l = importlib.machinery.SourceFileLoader("gi", "scripts/gs-interpolation"); s = importlib.util.spec_from_loader("gi", l)
gi = importlib.util.module_from_spec(s); l.exec_module(gi)
def shape(v):
    top, middle, bottom = sorted(v, key=lambda p: (p[1], p[0]))
    left = min(v, key=lambda p: (p[0], p[1]))
    which = "top" if left is top else "middle" if left is middle else "bottom"
    flat = "flat-top" if middle[1] == top[1] else "flat-bottom" if middle[1] == bottom[1] else ""
    return ("mirrored" if gi.middle_on_left(v) else "plain") + " left=" + which + (" " + flat if flat else "")
def study(name, show=0):
    commands, answers = gi.load(name)
    final = {}
    tris = gi.triangles(commands)
    for n, (v, scissor) in enumerate(tris):
        for y, xs in gi.covered(v, scissor).items():
            for x in xs: final[(x, y)] = n
    per = collections.defaultdict(lambda: [0, 0]); byshape = collections.defaultdict(lambda: [0, 0])
    rules = {}
    for (x, y), n in final.items():
        v = tris[n][0]
        for ch in range(3):
            if (n, ch) not in rules: rules[(n, ch)] = gi.block_model(v, None, ch)
            lo = min(p[2][ch] for p in v); hi = max(p[2][ch] for p in v)
            want = max(lo, min(hi, rules[(n, ch)](x, y)))
            got = (answers[y * gi.WIDTH + x] >> (8 * ch)) & 0xFF
            per[n][0] += want != got; per[n][1] += 1
            byshape[shape(v)][0] += want != got; byshape[shape(v)][1] += 1
    print(name)
    for k, (bad, tot) in sorted(byshape.items()): print("   %-34s %5d of %6d differ (%.2f%%)" % (k, bad, tot, 100 * bad / tot))
    worst = sorted(per.items(), key=lambda kv: -kv[1][0])[:show]
    return tris, answers, final, worst
if __name__ == "__main__":
    for name in sys.argv[1:] or ["gouraud-triangles", "invariance"]:
        tris, answers, final, worst = study(name, 6)
        for n, (bad, tot) in worst:
            print("   triangle %d: %d of %d differ; %s; vertices %s" % (n, bad, tot, shape(tris[n][0]), [(p[0] / 16, p[1] / 16, p[2][:3]) for p in tris[n][0]]))

def pair_shifts(name, n, ch):
    """For triangle n, the range of a constant added to the rule's value that would make every pixel of
    each pair of rows right, in 1/1024ths."""
    commands, answers = gi.load(name)
    tris = gi.triangles(commands)
    v, scissor = tris[n]
    rows = gi.covered(v, scissor)
    final = {}
    for m, (vv, sc) in enumerate(tris):
        for y, xs in gi.covered(vv, sc).items():
            for x in xs: final[(x, y)] = m
    mirrored = gi.middle_on_left(v)
    if mirrored:
        mv = [(16 - p[0], p[1], p[2]) for p in v]; rule = gi.block_rule(mv, ch, True); val = lambda x, y: rule(1 - x, y)
    else:
        rule = gi.block_rule(v, ch); val = rule
    lo_c = min(p[2][ch] for p in v); hi_c = max(p[2][ch] for p in v)
    out = {}
    for y, xs in sorted(rows.items()):
        pair = y // 2
        lo, hi = out.get(pair, (-10**9, 10**9))
        for x in xs:
            if final.get((x, y)) != n: continue
            got = (answers[y * gi.WIDTH + x] >> (8 * ch)) & 0xFF
            if got in (lo_c, hi_c): continue
            r = val(x, y)
            lo = max(lo, floor((got - r) * 1024)); hi = min(hi, floor((got + 1 - r) * 1024))
        out[pair] = (lo, hi)
    return out
if __name__ == "__main__" and len(sys.argv) == 1:
    for ch in range(3):
        sh = pair_shifts("gouraud-triangles", 64, ch)
        print("triangle 64 channel %d, shift needed per pair of rows (1/1024):" % ch, " ".join("[%d,%d]" % sh[k] if sh[k][0] > -10**8 else "-" for k in sorted(sh)))
