import sys, math, collections
src = open("experiments/models/lod-analysis.py").read().split("stats = collections.Counter()")[0]
S = {0: -0.5625, 1: -0.5, 2: -0.53125, 3: -0.96875}
for name in ("marked-mipmaps", "q-ramps", "marked-bilinear-mipmaps"):
    sys.argv = ["x", name]; g = {}
    try: exec(src, g)
    except Exception as e: print(name, e); continue
    res = collections.Counter(); n = 0
    for (x, y), (v, tex1) in g["final"].items():
        if (tex1 >> 6) & 7 != 2 or tex1 & 1: continue
        want = ((g["answers"][y*512+x] >> 16) & 0xFF) // 36
        L = (tex1 >> 19) & 3; k = (tex1 >> 32) & 0xFFF
        if k & 0x800: k -= 0x1000
        (x0, y0, _, q0), (x1, y1, _, q1), (x2, y2, _, q2) = v
        d = (x1 - x0) * (y2 - y0) - (x2 - x0) * (y1 - y0)
        def lvl(fx, fy, s, mode):
            px, py = fx * 16, fy * 16
            w1 = ((px - x0) * (y2 - y0) - (x2 - x0) * (py - y0)) / d
            w2 = ((x1 - x0) * (py - y0) - (px - x0) * (y1 - y0)) / d
            q = q0 + w1 * (q1 - q0) + w2 * (q2 - q0)
            if q <= 0: return -1
            t = math.log2(q) * (1 << L)
            if mode: t = math.floor(t * 16) / 16
            return min(6, max(0, math.floor(k / 16 - t - s / 16 + 0.5)))
        n += 1
        res["pixel floor16 (now)"] += lvl(x, y, 0, True) == want
        for ax, ay in ((0, 0), (1, 0), (0, 1), (1, 1), (0.5, 0.5)):
            res[f"block {ax},{ay} per-L shift"] += lvl(x // 2 * 2 + ax, y // 2 * 2 + ay, S[L], False) == want
    print(name, n, {k: n - v for k, v in res.items()})
