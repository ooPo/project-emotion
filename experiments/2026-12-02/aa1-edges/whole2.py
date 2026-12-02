"""whole.py's misses by how far the edge leans (its slope's size in eighths), by its length in
pixels, and by the sign of the miss.  usage: whole2.py <name>"""
import sys, collections
sys.argv = sys.argv[:2]
import whole
from whole import *
for label, keyf in (("slope in eighths", lambda e: abs(e["s"]) * 8 // U), ("length in pixels / 8", lambda e: e["major"] // 128),
                    ("leans (slope sign), kind", lambda e: (e["s"] > 0, e["steep"], e["inward"]))):
    total = collections.Counter(); wrong = collections.Counter(); cache = {}; signs = collections.Counter()
    for ti, i, x, y, p, o, tall, wide in pixels:
        if (ti, i) not in cache:
            frame, cell, a, b, c = tris[ti]; es = ((a, b), (b, c), (c, a))
            cache[(ti, i)] = setup(es[i][0], es[i][1], o, {}, (a, b, c))
        e = cache[(ti, i)]; key = (e["steep"], keyf(e)) if label != "leans (slope sign), kind" else keyf(e)
        total[key] += 1; got = cover(e, x, y)
        if got != p: wrong[key] += 1; signs[(key, got - p)] += 1
    print(label)
    for key in sorted(total): print("    ", key, wrong[key], "of", total[key], {k[1]: v for k, v in signs.items() if k[0] == key})
