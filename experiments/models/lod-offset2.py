import sys, math, collections
exec(open("experiments/models/lod-analysis.py").read().split("stats = collections.Counter()")[0])
def lod_at(v, tex1, fx, fy):
    L = (tex1 >> 19) & 3; k = (tex1 >> 32) & 0xFFF
    if k & 0x800: k -= 0x1000
    (x0, y0, _, q0), (x1, y1, _, q1), (x2, y2, _, q2) = v
    d = (x1 - x0) * (y2 - y0) - (x2 - x0) * (y1 - y0)
    px, py = fx * 16, fy * 16
    w1 = ((px - x0) * (y2 - y0) - (x2 - x0) * (py - y0)) / d
    w2 = ((x1 - x0) * (py - y0) - (px - x0) * (y1 - y0)) / d
    q = q0 + w1 * (q1 - q0) + w2 * (q2 - q0)
    if q == 0: return 99
    lod = k / 16 - math.floor(math.log2(abs(q)) * (1 << L) * 16) / 16
    return min(6, max(0, math.floor(lod + 0.5)))
opts = {}
for dx in (-1, -0.5, 0, 0.5, 1):
    for dy in (-1, -0.5, 0, 0.5, 1):
        opts[f"off {dx},{dy}"] = (lambda dx, dy: lambda x, y: (x + dx, y + dy))(dx, dy)
for bx in (0, 1):
    for by in (0, 1):
        opts[f"block2 px {bx},{by}"] = (lambda bx, by: lambda x, y: (x // 2 * 2 + bx, y // 2 * 2 + by))(bx, by)
opts["block2 centre"] = lambda x, y: (x // 2 * 2 + 0.5, y // 2 * 2 + 0.5)
score = collections.Counter(); n = 0
for (x, y), (v, tex1) in final.items():
    if (tex1 >> 6) & 7 != 2 or tex1 & 1: continue
    want = ((answers[y * 512 + x] >> 16) & 0xFF) // 36
    n += 1
    for name, f in opts.items():
        score[name] += lod_at(v, tex1, *f(x, y)) == want
for name, s in score.most_common(): print(f"{name:20} {s}/{n}")
