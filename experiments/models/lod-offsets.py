import sys, math, collections
exec(open("experiments/models/lod-analysis.py").read().split("stats = collections.Counter()")[0])
pix = []
for (x, y), (v, tex1) in final.items():
    mmin = (tex1 >> 6) & 7; lcm = tex1 & 1; L = (tex1 >> 19) & 3; k = (tex1 >> 32) & 0xFFF
    if k & 0x800: k -= 0x1000
    if mmin != 2 or lcm: continue
    pix.append((x, y, v, k, L, ((answers[y * 512 + x] >> 16) & 0xFF) // 36))
def q_at(v, px, py):
    (x0, y0, _, q0), (x1, y1, _, q1), (x2, y2, _, q2) = v
    d = (x1 - x0) * (y2 - y0) - (x2 - x0) * (y1 - y0)
    w1 = ((px - x0) * (y2 - y0) - (x2 - x0) * (py - y0)) / d
    w2 = ((x1 - x0) * (py - y0) - (px - x0) * (y1 - y0)) / d
    return q0 + w1 * (q1 - q0) + w2 * (q2 - q0)
results = []
for dx in (-8, -4, 0, 4, 8, 12, 16):
    for dy in (-8, -4, 0, 4, 8, 12, 16):
        right = 0
        for x, y, v, k, L, want in pix:
            q = q_at(v, x * 16 + dx, y * 16 + dy)
            if q == 0: continue
            lod = k / 16 - math.log2(abs(q)) * (1 << L)
            right += min(6, max(0, math.floor(lod + 0.5))) == want
        results.append((100 * right / len(pix), dx, dy))
for r in sorted(results, reverse=True)[:6]: print(f"{r[0]:6.2f}%  Q sampled at +{r[1]/16} x, +{r[2]/16} y")
print("at the corner:", [f"{r[0]:.2f}%" for r in results if r[1] == 0 and r[2] == 0])

per = collections.defaultdict(lambda: [0, 0, []])
for x, y, v, k, L, want in pix:
    q = q_at(v, x * 16, y * 16)
    lod = k / 16 - math.log2(abs(q)) * (1 << L)
    got = min(6, max(0, math.floor(lod + 0.5)))
    e = per[id(v)]; e[1] += 1
    if got != want:
        e[0] += 1; e[2].append(round(lod - want, 2))
    e.append((L, k, [round(p[3], 3) for p in v]))
for key, e in sorted(per.items(), key=lambda t: -t[1][0])[:10]:
    L, k, qs = e[3]
    print(f"misses {e[0]:3}/{e[1]:3}  L {L} K {k/16:6.2f} q {qs}  lod - console level at misses: {sorted(e[2])[:8]}...")

worst = max(per.items(), key=lambda t: t[1][0])[0]
cells = [(x, y, k, L, want) for x, y, v, k, L, want in pix if id(v) == worst]
v = [vv for x, y, vv, k, L, want in pix if id(vv) == worst][0]
print("vertices (x, y, q):", [(p[0]/16, p[1]/16, round(p[3], 3)) for p in v])
xs = sorted({c[0] for c in cells}); ys = sorted({c[1] for c in cells})
grid = {(c[0], c[1]): c for c in cells}
print("console level / exact level, by row:")
for y in ys:
    line = f"{y:3} "
    for x in range(xs[0], xs[-1] + 1):
        if (x, y) not in grid: line += "   "; continue
        _, _, k, L, want = grid[(x, y)]
        q = q_at(v, x * 16, y * 16)
        got = min(6, max(0, math.floor(k / 16 - math.log2(abs(q)) * (1 << L) + 0.5)))
        line += f" {want}{got}" if want != got else f" {want}."
    print(line)
