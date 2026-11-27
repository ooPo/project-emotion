import sys, math, collections, importlib.machinery, importlib.util, struct
src = open("experiments/models/lod-analysis.py").read().split("stats = collections.Counter()")[0]
suites = {}
for name in ("marked-mipmaps", "q-ramps"):
    sys.argv = ["x", name]; g = {}
    exec(src, g)
    suites[name] = [(x, y, v, tex1, ((g["answers"][y * 512 + x] >> 16) & 0xFF) // 36)
                    for (x, y), (v, tex1) in g["final"].items() if (tex1 >> 6) & 7 == 2 and not tex1 & 1]
def level(v, tex1, fx, fy, mode):
    L = (tex1 >> 19) & 3; k = (tex1 >> 32) & 0xFFF
    if k & 0x800: k -= 0x1000
    (x0, y0, _, q0), (x1, y1, _, q1), (x2, y2, _, q2) = v
    d = (x1 - x0) * (y2 - y0) - (x2 - x0) * (y1 - y0)
    px, py = fx * 16, fy * 16
    w1 = ((px - x0) * (y2 - y0) - (x2 - x0) * (py - y0)) / d
    w2 = ((x1 - x0) * (py - y0) - (px - x0) * (y1 - y0)) / d
    q = q0 + w1 * (q1 - q0) + w2 * (q2 - q0)
    if q <= 0: return -1
    t = math.log2(q) * (1 << L)
    if mode == "floor16": t = math.floor(t * 16) / 16
    return min(6, max(0, math.floor(k / 16 - t + 0.5)))
res = []
for block in (1, 2):
  for mode in ("exact", "floor16"):
    for ax in [i / 4 for i in range(-4, 9)]:
      for ay in [i / 4 for i in range(-4, 9)]:
        if block == 1 and ay not in (0, -0.5, 0.5): pass
        tot = {}
        for name, px in suites.items():
            ok = 0
            for x, y, v, tex1, want in px:
                bx, by = (x // 2 * 2, y // 2 * 2) if block == 2 else (x, y)
                ok += level(v, tex1, bx + ax, by + ay, mode) == want
            tot[name] = len(px) - ok
        res.append((sum(tot.values()), tot, block, mode, ax, ay))
res.sort(key=lambda r: r[0])
for r in res[:12]: print(r)
