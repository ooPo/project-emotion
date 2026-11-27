import sys, math, collections
for name in ("q-ramps", "marked-mipmaps"):
    sys.argv = ["x", name]; g = {}
    exec(open("experiments/models/lod-analysis.py").read().split("stats = collections.Counter()")[0], g)
    final, answers = g["final"], g["answers"]
    lv = {}
    for (x, y), (v, tex1) in final.items():
        if (tex1 >> 6) & 7 == 2 and not tex1 & 1: lv[(x, y)] = (((answers[y*512+x] >> 16) & 0xFF) // 36, id(v))
    cx = collections.Counter(); cy = collections.Counter()
    for (x, y), (l, t) in lv.items():
        o = lv.get((x + 1, y))
        if o and o[1] == t and o[0] != l: cx[(x + 1) % 2] += 1
        o = lv.get((x, y + 1))
        if o and o[1] == t and o[0] != l: cy[(y + 1) % 2] += 1
    print(name, "level changes at x parity", dict(cx), "y parity", dict(cy))
