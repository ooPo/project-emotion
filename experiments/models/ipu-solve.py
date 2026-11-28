import pickle, math, collections, itertools
exec(open("experiments/models/ipu-residual.py").read().split('if __name__')[0])
R2 = math.sqrt(2)
D = [[C[x][u] / R2 for u in range(8)] for x in range(8)]
feas = collections.Counter(); devs = collections.Counter(); examples = []
for name, f, ps2, pix in rows:
    cols = sorted({i % 8 for i in range(64) if f[i]})
    if not 1 <= len(cols) <= 2: continue
    for y in range(8):
        if any(p in (-256, 255) for p in ps2[y * 8:y * 8 + 8]): continue
        ex = [R2 * sum(C[y][v] * f[v * 8 + u] for v in range(8)) * 16 for u in cols]
        if any(abs(e) > 32000 for e in ex): continue
        base = [math.floor(e + 0.5) for e in ex]
        ok = []
        for d in itertools.product(range(-3, 4), repeat=len(cols)):
            s = [b + dd for b, dd in zip(base, d)]
            if all(wrapclip(math.floor(sum(D[x][u] * sv / 16 for u, sv in zip(cols, s)) + 0.5)) == ps2[y * 8 + x] for x in range(8)):
                ok.append(d)
        zero = tuple([0] * len(cols))
        feas["none" if not ok else "exact ok" if zero in ok else "needs deviation"] += 1
        if ok and zero not in ok:
            # report the feasible deviation nearest zero, with each column's exact fraction
            best = min(ok, key=lambda d: sum(abs(v) for v in d))
            for u, e, b, dd in zip(cols, ex, base, best):
                if dd: devs[(dd, round((e - math.floor(e)) * 8))] += 1
            if len(examples) < 14: examples.append((name, [(i // 8, i % 8, f[i]) for i in range(64) if f[i]], y, [round(e, 3) for e in ex], ok[:6]))
        if not ok and len(examples) < 14: examples.append(("INFEASIBLE", name, [(i // 8, i % 8, f[i]) for i in range(64) if f[i]], y, [round(e, 3) for e in ex]))
print(dict(feas)); print(sorted(devs.items()))
for e in examples: print(e)
