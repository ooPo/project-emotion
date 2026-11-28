import pickle, math, collections, sys
exec(open("experiments/models/ipu-residual.py").read().split('if __name__')[0])
R2 = math.sqrt(2)
print("== column-0 blocks: the first pass alone; out = S/4, the same along a row")
n_rows = uneven = 0; near = []
for name, f, ps2, pix in rows:
    k = [i for i in range(64) if f[i]]
    if len(k) < 2 or not all(i % 8 == 0 for i in k): continue
    for y in range(8):
        S = R2 * sum(C[y][v] * f[v * 8] for v in range(8))
        got = set(ps2[y * 8:y * 8 + 8]); n_rows += 1
        if len(got) > 1: uneven += 1; continue
        p = got.pop()
        if p in (-256, 255) or abs(S) >= 2047: continue
        near.append((S / 4 - math.floor(S / 4), p - math.floor(S / 4), S))
print(n_rows, "rows,", uneven, "not constant along x")
near.sort()
# where, in the fraction of S/4, does the PS2 step up?
up = [fr for fr, d, S in near if d == 1]; down = [fr for fr, d, S in near if d == 0]
print("steps up above fraction", min(up), "; stays down below", max(down), "; others:", [d for fr, d, S in near if d not in (0, 1)][:5])
print("overlap region:", [(round(fr, 4), d, round(S, 3)) for fr, d, S in near if min(up) - 0.02 <= fr <= max(down) + 0.02])
print("== row-0 blocks: the second pass alone, from S = F/2 exactly")
bad = []
for name, f, ps2, pix in rows:
    k = [i for i in range(64) if f[i]]
    if len(k) < 2 or not all(i < 8 for i in k): continue
    e = exact(f)
    for x in range(8):
        col = {ps2[y * 8 + x] for y in range(8)}
        if len(col) > 1: print("varies down a column!", name, k); break
        p = col.pop()
        if p in (-256, 255): continue
        fr = e[x] - math.floor(e[x])
        bad.append((fr, p - math.floor(e[x]), [f[i] for i in k], k, x))
bad.sort()
up = [b[0] for b in bad if b[1] == 1]; down = [b[0] for b in bad if b[1] == 0]
print(len(bad), "samples; steps up above", min(up), "stays down below", max(down))
for b in bad:
    if min(up) - 0.03 <= b[0] <= max(down) + 0.03: print("  ", round(b[0], 4), b[1:])
