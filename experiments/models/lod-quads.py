import sys, math, collections
exec(open("experiments/models/lod-offsets.py").read().split("results = []")[0])
results = []
for ox in (0, 8, 16):
    for oy in (0, 8, 16):
        for qx in (1, 2):
            for qy in (1, 2):
                right = 0
                for x, y, v, k, L, want in pix:
                    bx, by = x // qx * qx, y // qy * qy
                    q = q_at(v, bx * 16 + ox, by * 16 + oy)
                    if q == 0: continue
                    lod = k / 16 - math.log2(abs(q)) * (1 << L)
                    right += min(6, max(0, math.floor(lod + 0.5))) == want
                results.append((100 * right / len(pix), qx, qy, ox / 16, oy / 16))
for r in sorted(results, reverse=True)[:8]:
    print(f"{r[0]:6.2f}%  blocks {r[1]}x{r[2]}, Q at +{r[3]}, +{r[4]} from the block's corner")
