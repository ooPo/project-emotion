import sys, math, collections
src = open("experiments/models/lod-analysis.py").read().split("stats = collections.Counter()")[0]
for name in ("game-filters", "marked-bilinear-mipmaps", "marked-mipmaps"):
    sys.argv = ["x", name]; g = {}; exec(src, g)
    res = collections.Counter(); n = 0
    for (x, y), (v, tex1) in g["final"].items():
        mmin = (tex1 >> 6) & 7
        if mmin not in (2, 4) or tex1 & 1 or not (tex1 >> 2) & 7: continue
        blue = (g["answers"][y*512+x] >> 16) & 0xFF
        if blue % 36: continue
        want = blue // 36
        L = (tex1 >> 19) & 3; k = (tex1 >> 32) & 0xFFF
        if k & 0x800: k -= 0x1000
        (x0, y0, _, q0), (x1, y1, _, q1), (x2, y2, _, q2) = v
        d = (x1 - x0) * (y2 - y0) - (x2 - x0) * (y1 - y0)
        def qat(fx, fy):
            px, py = fx * 16, fy * 16
            w1 = ((px - x0) * (y2 - y0) - (x2 - x0) * (py - y0)) / d
            w2 = ((x1 - x0) * (py - y0) - (px - x0) * (y1 - y0)) / d
            q = q0 + w1 * (q1 - q0) + w2 * (q2 - q0)
            return min(max(q, min(q0, q1, q2)), max(q0, q1, q2))
        old_t = math.floor(math.log2(qat(x, y)) * (1 << L) * 16) / 16
        old = min(6, max(0, math.floor(k / 16 - old_t + 0.5)))
        lg = math.floor(math.log2(qat(x | 1, y & ~1)) * 256) / 256
        new = min(6, max(0, math.floor(k / 16 - lg * (1 << L) + 9 / 256 + 0.5)))
        n += 1; res["old"] += old != want; res["new"] += new != want
    print(name, n, dict(res))
