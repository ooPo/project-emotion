"""Which rule the GS interpolates fog by: gs-probe's fog suite scored with fog by colour's blocks
(scripts/gs-interpolation), by the exact plane, and by depth's groups of four (scripts/gs-depth),
colour by its own rule each time."""
import sys, collections, importlib.machinery, importlib.util
from fractions import Fraction
from math import floor
exec(open("experiments/models/fog-residual.py").read().split('if __name__ ==')[0])
l = importlib.machinery.SourceFileLoader("gd", "scripts/gs-depth"); s = importlib.util.spec_from_loader("gd", l)
gd = importlib.util.module_from_spec(s); l.exec_module(gd)
def score(name, fog_model):
    commands, answers = gi.load(name); tris = fogged(commands)
    final = {}
    for n, (v, sc, fc) in enumerate(tris):
        for y, xs in gi.covered(v, sc).items():
            for x in xs: final[(x, y)] = n
    rules = {}; bad = 0
    for (x, y), n in final.items():
        v, sc, fc = tris[n]
        if n not in rules:
            fv = [(p[0], p[1], (p[2][4],)) for p in v]
            rules[n] = ([gi.block_model(v, None, ch) for ch in (0, 1, 2)], fog_model(fv))
        cl = lambda ch, val: max(min(p[2][ch] for p in v), min(max(p[2][ch] for p in v), val))
        C = [cl(ch, rules[n][0][ch](x, y)) for ch in range(3)]; F = cl(4, rules[n][1](x, y))
        got = tuple((answers[y * gi.WIDTH + x] >> (8 * i)) & 0xFF for i in range(3))
        bad += tuple((F * C[i] + (256 - F) * ((fc >> (8 * i)) & 0xFF)) >> 8 for i in range(3)) != got
    return bad, len(final)
if __name__ == "__main__":
    models = {"colour's blocks": lambda fv: gi.block_model(fv, None, 0), "the exact plane": lambda fv: gi.exact_model(fv, None, 0),
              "depth's groups of four": lambda fv: gd.fours(40)(fv)}
    for label, m in models.items():
        print("%-24s %d of %d pixels wrong" % ((label,) + score("fog", m)))
