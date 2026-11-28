"""Whether the GS fogs a pixel from its colour and fog as whole numbers or with some of their
fraction: gs-probe's fog suite scored with each kept to 0 to 6 bits below the point before
(F * C + (256 - F) * FOGCOL) >> 8."""
import sys, collections
from fractions import Fraction
from math import floor
exec(open("experiments/models/fog-residual.py").read().split('if __name__')[0])
def fractional(v, ch):
    if gi.middle_on_left(v):
        rule = gi.block_rule([(16 - p[0], p[1], p[2]) for p in v], ch, True)
        return lambda x, y: rule(1 - x, y)
    return gi.block_rule(v, ch)
def study(name="fog"):
    commands, answers = gi.load(name); tris = fogged(commands)
    final = {}
    for n, (v, sc, fc) in enumerate(tris):
        for y, xs in gi.covered(v, sc).items():
            for x in xs: final[(x, y)] = n
    rules = {}; rows = []
    for (x, y), n in final.items():
        v, sc, fc = tris[n]
        if n not in rules: rules[n] = [fractional(v, ch) for ch in (0, 1, 2, 4)]
        vals = []
        for i, ch in enumerate((0, 1, 2, 4)):
            lo = min(p[2][ch] for p in v); hi = max(p[2][ch] for p in v)
            vals.append(max(Fraction(lo), min(Fraction(hi), rules[n][i](x, y))))     # clamped, with its fraction
        got = tuple((answers[y * gi.WIDTH + x] >> (8 * i)) & 0xFF for i in range(3))
        rows.append((vals, tuple((fc >> (8 * i)) & 0xFF for i in range(3)), got))
    return rows
if __name__ == "__main__":
    rows = study()
    def cutf(v, bits): return Fraction(floor(v * (1 << bits)), 1 << bits)
    res = []
    for cb in range(0, 7):
        for fb in range(0, 7):
            bad = 0
            for vals, fog, got in rows:
                F = cutf(vals[3], fb)
                if tuple(floor((F * cutf(vals[i], cb) + (256 - F) * fog[i]) / 256) for i in range(3)) != got: bad += 1
            res.append((bad, cb, fb))
    for bad, cb, fb in sorted(res)[:10]: print("colour kept to %d bits, fog to %d: %d of %d pixels wrong" % (cb, fb, bad, len(rows)))
