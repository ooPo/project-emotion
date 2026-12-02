"""For each steep edge of whole triangles: which of the four places a group of four columns
could start (and, for a shallow edge, which column is on the line) lets the rule's own line
meet every pixel; beside the columns its groups might be counted from.  usage: whole4.py <name>"""
import sys, collections
sys.argv = sys.argv[:2]
from whole import *
by = collections.defaultdict(list)
for ti, i, x, y, p, o, tall, wide in pixels: by[(ti, i)].append((x, y, p, o))
agree = collections.Counter(); n = 0
for (ti, i), v in sorted(by.items()):
    if len(v) < 16: continue
    frame, cell, a, b, c = tris[ti]; es = ((a, b), (b, c), (c, a))
    e = setup(es[i][0], es[i][1], v[0][3], {}, (a, b, c))
    if not e["steep"]: continue
    good = []
    for G in range(4):
        e2 = dict(e, g=G, j0=2 if e["inward"] else 1)
        if all(cover(e2, x, y) == p for x, y, p, o in v): good.append(G)
    if len(good) != 1: continue
    n += 1
    u, w = es[i]; third = es[(i + 1) % 3][1]
    O = min(u, w) if e["inward"] else max(u, w); other = w if O is u else u
    cols = {"outer": O[0] // 16, "other": other[0] // 16, "third": third[0] // 16, "least": min(a[0], b[0], c[0]) // 16, "most": max(a[0], b[0], c[0]) // 16,
            "top": min((q[1], q[0]) for q in (a, b, c))[1] // 16, "bottom": max((q[1], q[0]) for q in (a, b, c))[1] // 16}
    for nm, col in cols.items():
        for add in range(4):
            agree[(e["inward"], nm, add)] += ((col + add) & ~1) % 4 == good[0]
            agree[(e["inward"], nm + " whole", add)] += (col + add) % 4 == good[0]
    agree[(e["inward"], "n", 0)] += 1
for inward in (True, False):
    print("left edges" if inward else "right edges", agree[(inward, "n", 0)])
    for k, vv in sorted(((k, vv) for k, vv in agree.items() if k[0] == inward and k[1] != "n"), key=lambda z: -z[1])[:8]: print("    ", k[1:], vv)
