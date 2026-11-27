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
    elif mode == "floor32": t = math.floor(t * 32) / 32
    elif mode == "floor8": t = math.floor(t * 8) / 8
    elif mode == "round16": t = math.floor(t * 16 + 0.5) / 16
    return min(6, max(0, math.floor(k / 16 - t + 0.5)))
qcache = {}
res = []
for mode in ("exact", "floor16", "floor32", "floor8", "round16"):
    for ax in [i / 8 for i in range(-8, 25)]:
      for ay in [0] + [i / 4 for i in range(-4, 9) if i]:
        tot = {}
        for name, px in suites.items():
            if name == "q-ramps" and ay != 0: tot[name] = qcache[(mode, ax)]; continue
            ok = 0
            for x, y, v, tex1, want in px:
                ok += level(v, tex1, x // 2 * 2 + ax, y // 2 * 2 + ay, mode) == want
            tot[name] = len(px) - ok
            if name == "q-ramps": qcache[(mode, ax)] = tot[name]
        res.append((sum(tot.values()), tot, mode, ax, ay))
res.sort(key=lambda r: r[0])
for r in res[:12]: print(r)
