"""For steep edges that aren't their triangle's tallest, with the group start pinned: which
column, of the edge's and the triangle's, the start is counted from.  usage: whole9.py <name>"""
import sys, collections
sys.argv = sys.argv[:2]
from whole import *
from whole6 import window
by = collections.defaultdict(list)
for ti, i, x, y, p, o, tall, wide in pixels: by[(ti, i)].append((x, y, p, o, tall, wide))
agree = collections.Counter()
for (ti, i), v in sorted(by.items()):
    if len(v) < 12 or v[0][4]: continue
    frame, cell, a, b, c = tris[ti]; es = ((a, b), (b, c), (c, a)); o = v[0][3]
    e = setup(es[i][0], es[i][1], o, {}, (a, b, c))
    if not e["steep"]: continue
    good = [G for G in range(4) if (lambda w: w[0] <= 256 and w[1] >= -256)(window(dict(e, g=G), [q[:4] for q in v]))]
    if len(good) != 1: continue
    u, w = es[i]; third = es[(i + 1) % 3][1]
    upper, lower = (u, w) if u[1] < w[1] else (w, u)
    top = min((a, b, c), key=lambda q: q[1]); bottom = max((a, b, c), key=lambda q: q[1]); middle = sorted((a, b, c), key=lambda q: q[1])[1]
    side = "left" if e["inward"] else "right"
    cols = {"upper": upper[0], "lower": lower[0], "third": third[0], "least": min(a[0], b[0], c[0]), "most": max(a[0], b[0], c[0]),
            "top": top[0], "bottom": bottom[0], "middle": middle[0]}
    # where the tallest edge is at the middle vertex's row
    t0, t1 = top, bottom
    cols["tallest at middle"] = t0[0] + (t1[0] - t0[0]) * (middle[1] - t0[1]) // (t1[1] - t0[1])
    for nm, col in cols.items():
        for add in range(4):
            agree[(side, nm, add)] += (((col // 16) + add) & ~1) % 4 == good[0]
            agree[(side, nm + " whole", add)] += ((col // 16) + add) % 4 == good[0]
    agree[(side, "n", 0)] += 1
for side in ("left", "right"):
    print(side, "edges:", agree[(side, "n", 0)])
    for k, vv in sorted(((k, vv) for k, vv in agree.items() if k[0] == side and k[1] != "n"), key=lambda z: -z[1])[:6]: print("    ", k[1:], vv)
