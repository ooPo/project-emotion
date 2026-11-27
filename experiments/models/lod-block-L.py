import sys, math, collections
src = open("experiments/models/lod-analysis.py").read().split("stats = collections.Counter()")[0]
pts = []
for name in ("marked-mipmaps", "q-ramps"):
    sys.argv = ["x", name]; g = {}; exec(src, g)
    for (x, y), (v, tex1) in g["final"].items():
        if (tex1 >> 6) & 7 != 2 or tex1 & 1: continue
        pts.append((name, x, y, v, tex1, ((g["answers"][y*512+x] >> 16) & 0xFF) // 36))
def term(v, tex1, fx, fy):
    L = (tex1 >> 19) & 3
    (x0, y0, _, q0), (x1, y1, _, q1), (x2, y2, _, q2) = v
    d = (x1 - x0) * (y2 - y0) - (x2 - x0) * (y1 - y0)
    px, py = fx * 16, fy * 16
    w1 = ((px - x0) * (y2 - y0) - (x2 - x0) * (py - y0)) / d
    w2 = ((x1 - x0) * (py - y0) - (px - x0) * (y1 - y0)) / d
    q = q0 + w1 * (q1 - q0) + w2 * (q2 - q0)
    return None if q <= 0 else math.log2(q) * (1 << L)
for ax, ay in ((1, 0), (0, 0)):
    for floor in (True, False):
        pre = []
        for name, x, y, v, tex1, want in pts:
            k = (tex1 >> 32) & 0xFFF
            if k & 0x800: k -= 0x1000
            t = term(v, tex1, x // 2 * 2 + ax, y // 2 * 2 + ay)
            if t is not None and floor: t = math.floor(t * 16) / 16
            pre.append((name, (tex1 >> 19) & 3, k, t, want))
        line = f"block {ax},{ay} {'floor16' if floor else 'exact  '}:"
        for L in range(4):
            best = None
            for e in [i / 32 for i in range(-64, 33)]:
                miss = collections.Counter()
                for name, l, k, t, want in pre:
                    if l != L: continue
                    got = -1 if t is None else min(6, max(0, math.floor(k / 16 - t - e / 16 + 0.5)))
                    miss[name] += got != want
                tot = sum(miss.values())
                if best is None or tot < best[0]: best = (tot, e, dict(miss))
            line += f"  L{L} e {best[1]:+.3f} {best[2]}"
        print(line)
