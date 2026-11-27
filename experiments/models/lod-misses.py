import sys, math, collections
exec(open("experiments/models/lod-analysis.py").read().split("stats = collections.Counter()")[0])
by = collections.Counter(); tot = collections.Counter()
examples = []
for (x, y), (v, tex1) in final.items():
    mmin = (tex1 >> 6) & 7; lcm = tex1 & 1; L = (tex1 >> 19) & 3; k = (tex1 >> 32) & 0xFFF
    mmag = (tex1 >> 5) & 1
    if k & 0x800: k -= 0x1000
    if mmin != 2: continue
    (x0, y0, _, q0), (x1, y1, _, q1), (x2, y2, _, q2) = v
    d = (x1 - x0) * (y2 - y0) - (x2 - x0) * (y1 - y0)
    px, py = x * 16, y * 16
    w1 = ((px - x0) * (y2 - y0) - (x2 - x0) * (py - y0)) / d
    w2 = ((x1 - x0) * (py - y0) - (px - x0) * (y1 - y0)) / d
    q = q0 + w1 * (q1 - q0) + w2 * (q2 - q0)
    lod = k / 16 if lcm else k / 16 - math.log2(abs(q)) * (1 << L)
    want = ((answers[y * 512 + x] >> 16) & 0xFF) // 36
    got = min(6, max(0, math.floor(lod + 0.5)))
    key = (f"L={L}", "lcm" if lcm else "q", "k<0" if k < 0 else "k>=0", f"mmag={mmag}")
    tot[key] += 1
    if want != got:
        by[key] += 1
        if len(examples) < 12: examples.append((x, y, round(lod, 3), got, want, L, k, lcm, round(q, 4)))
for key in sorted(tot): print(key, f"{by[key]} of {tot[key]}")
for e in examples: print("  x,y", e[:2], "lod", e[2], "ours", e[3], "console", e[4], "L", e[5], "K", e[6], "lcm", e[7], "q", e[8])
