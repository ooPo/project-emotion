"""Do a triangle's other edges count their groups of four columns from where its tallest edge
does? For each steep edge that isn't the tallest and whose group start is pinned: the start
less the tallest edge's own (by the rule), modulo 4, by the sides the two edges are on.
usage: whole8.py <name>"""
import sys, collections
sys.argv = sys.argv[:2]
from whole import *
from whole6 import window
by = collections.defaultdict(list)
for ti, i, x, y, p, o, tall, wide in pixels: by[(ti, i)].append((x, y, p, o, tall, wide))
tab = collections.Counter()
for (ti, i), v in sorted(by.items()):
    if len(v) < 12 or v[0][4]: continue
    frame, cell, a, b, c = tris[ti]; es = ((a, b), (b, c), (c, a)); o = v[0][3]
    e = setup(es[i][0], es[i][1], o, {}, (a, b, c))
    if not e["steep"]: continue
    good = [G for G in range(4) if (lambda w: w[0] <= 256 and w[1] >= -256)(window(dict(e, g=G), [q[:4] for q in v]))]
    if len(good) != 1: continue
    tall = max((abs(q[1] - p[1]), j) for j, (p, q) in enumerate(es))[1]
    et = setup(es[tall][0], es[tall][1], o, {}, (a, b, c))
    tab[("edge " + ("left" if e["inward"] else "right"), "tallest " + (("left" if et["inward"] else "right") if et["steep"] else "shallow"), (good[0] - et["g"]) % 4)] += 1
for k in sorted(tab): print(k, tab[k])
