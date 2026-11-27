import sys, math, collections
exec(open("experiments/models/lod-analysis.py").read().split("stats = collections.Counter()")[0])
per = collections.defaultdict(lambda: [0, 0, []])
for (x, y), (v, tex1) in final.items():
    mmin = (tex1 >> 6) & 7; lcm = tex1 & 1; L = (tex1 >> 19) & 3; k = (tex1 >> 32) & 0xFFF
    if k & 0x800: k -= 0x1000
    if mmin != 2 or lcm: continue
    (x0, y0, _, q0), (x1, y1, _, q1), (x2, y2, _, q2) = v
    d = (x1 - x0) * (y2 - y0) - (x2 - x0) * (y1 - y0)
    px, py = x * 16, y * 16
    w1 = ((px - x0) * (y2 - y0) - (x2 - x0) * (py - y0)) / d
    w2 = ((x1 - x0) * (py - y0) - (px - x0) * (y1 - y0)) / d
    q = q0 + w1 * (q1 - q0) + w2 * (q2 - q0)
    lod = k / 16 - math.floor(math.log2(abs(q)) * (1 << L) * 16) / 16
    want = ((answers[y * 512 + x] >> 16) & 0xFF) // 36
    got = min(6, max(0, math.floor(lod + 0.5)))
    e = per[id(v)]; e[0] += 1; e[1] += want != got; e[2].append((x, y, q, lod, got, want, L, k, v))
worst = sorted(per.values(), key=lambda e: -e[1])
print("total misses", sum(e[1] for e in worst), "of", sum(e[0] for e in worst))
for n, m, px in worst[:5]:
    x, y, q, lod, got, want, L, k, v = px[0]
    print(f"\n{m}/{n} off, L {L} K {k/16}, verts", [(a/16 - 0, b/16, round(qq, 3)) for a, b, _, qq in v])
    rows = collections.defaultdict(list)
    for x, y, q, lod, got, want, *_ in px: rows[y].append((x, q, lod, got, want))
    for y in sorted(rows)[::max(1, len(rows)//6)]:
        r = sorted(rows[y])[::max(1, len(rows[y])//8)]
        print(f"  y {y}: " + " ".join(f"x{x} q{q:.3f} lod{lod:.2f} {got}/{want}" for x, q, lod, got, want in r))
