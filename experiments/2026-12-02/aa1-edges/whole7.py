"""Steep edges of whole triangles whose group start is pinned (the line shifted no more than a
quarter unit): the start modulo 4 beside the rule's, and what the triangle looks like where
they differ.  usage: whole7.py <name>"""
import sys, collections
sys.argv = sys.argv[:2]
from whole import *
from whole6 import window
by = collections.defaultdict(list)
for ti, i, x, y, p, o, tall, wide in pixels: by[(ti, i)].append((x, y, p, o, tall, wide))
tab = collections.Counter()
for (ti, i), v in sorted(by.items()):
    if len(v) < 16: continue
    frame, cell, a, b, c = tris[ti]; es = ((a, b), (b, c), (c, a))
    e = setup(es[i][0], es[i][1], v[0][3], {}, (a, b, c))
    if not e["steep"]: continue
    good = []
    for G in range(4):
        lo, hi = window(dict(e, g=G), [q[:4] for q in v])
        if lo <= 256 and hi >= -256: good.append(G)
    if len(good) != 1: continue
    u, w = es[i]; third = es[(i + 1) % 3][1]
    O = min(u, w) if e["inward"] else max(u, w); other = w if O is u else u
    ys = sorted(q[1] for q in (a, b, c))
    where = "third above" if third[1] <= min(u[1], w[1]) else "third below" if third[1] >= max(u[1], w[1]) else "third between"
    diff = (good[0] - e["g"]) % 4
    tab[("left" if e["inward"] else "right", "tallest" if v[0][4] else "not", where, "outer on top" if O[1] < other[1] else "outer below", diff)] += 1
    if diff: print("left " if e["inward"] else "right", "off by", diff, "outer col", O[0] // 16, "other", other[0] // 16, "third", third[0] // 16, where, "tallest" if v[0][4] else "", "outer on top" if O[1] < other[1] else "outer below",
                   "cols mod 4:", (O[0] // 16) % 4, (other[0] // 16) % 4, (third[0] // 16) % 4, "good", good[0])
for k in sorted(tab): print(k, tab[k])
