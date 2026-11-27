import sys, math, collections
src = open("experiments/models/lod-analysis.py").read().split("stats = collections.Counter()")[0]
pts = []
par = collections.Counter()
for name in ("game-filters", "marked-bilinear-mipmaps", "marked-mipmaps"):
    sys.argv = ["x", name]; g = {}; exec(src, g)
    lv = {}
    for (x, y), (v, tex1) in g["final"].items():
        mmin = (tex1 >> 6) & 7
        if mmin not in (2, 4) or tex1 & 1 or not (tex1 >> 2) & 7: continue
        blue = (g["answers"][y*512+x] >> 16) & 0xFF
        if blue % 36: continue
        pts.append((x, y, v, tex1, blue // 36)); lv[(x, y)] = (blue // 36, id(v))
    for (x, y), (l, t) in lv.items():
        for dx, dy, axis in ((1, 0, "x"), (0, 1, "y")):
            o = lv.get((x + dx, y + dy))
            if o and o[1] == t and o[0] != l: par[(axis, (x + dx if axis == "x" else y + dy) % 2)] += 1
print("level changes by axis and parity", dict(par))
def lvl(v, tex1, fx, fy, P, e):
    L = (tex1 >> 19) & 3; k = (tex1 >> 32) & 0xFFF
    if k & 0x800: k -= 0x1000
    (x0, y0, _, q0), (x1, y1, _, q1), (x2, y2, _, q2) = v
    d = (x1 - x0) * (y2 - y0) - (x2 - x0) * (y1 - y0)
    px, py = fx * 16, fy * 16
    w1 = ((px - x0) * (y2 - y0) - (x2 - x0) * (py - y0)) / d
    w2 = ((x1 - x0) * (py - y0) - (px - x0) * (y1 - y0)) / d
    q = q0 + w1 * (q1 - q0) + w2 * (q2 - q0)
    q = min(max(q, min(q0, q1, q2)), max(q0, q1, q2))
    lg = math.log2(q)
    if P: lg = math.floor(lg * 2**P) / 2**P
    return min(6, max(0, math.floor(k / 16 - lg * (1 << L) + e + 0.5)))
res = []
for ax in [i / 4 for i in range(-2, 7)]:
    for ay in [i / 4 for i in range(-2, 7)]:
        miss = sum(lvl(v, t, x // 2 * 2 + ax, y // 2 * 2 + ay, 8, 9 / 256) != w for x, y, v, t, w in pts)
        res.append((miss, "block", ax, ay))
miss = sum(lvl(v, t, x, y, 8, 9 / 256) != w for x, y, v, t, w in pts); res.append((miss, "pixel", 0, 0))
res.sort(); print(len(pts), res[:8], [r for r in res if r[1] == "pixel"])
