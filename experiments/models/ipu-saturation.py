import pickle, math, collections, sys
exec(open("experiments/models/ipu-residual.py").read().split('if __name__')[0])
R2 = math.sqrt(2)
def first_pass(f):
    return [[sum(C[y][v] * f[v * 8 + u] for v in range(8)) for u in range(8)] for y in range(8)]
def model(f, how):
    T = first_pass(f); out = []
    for y in range(8):
        row = []
        for u in range(8):
            s = T[y][u] * R2          # the hardware's scale, by the threshold
            if how == "wrap": s = (s + 2048) % 4096 - 2048
            elif how == "sat": s = max(-2048, min(2047, s))
            row.append(s / R2)
        out += [sum(C[x][u] * row[u] for u in range(8)) for x in range(8)]
    return out
for how in ("none", "wrap", "sat"):
    tot = collections.Counter()
    for name, f, ps2, pix in rows:
        m = model(f, how)
        for i in range(64):
            p = wrapclip(round(m[i]))
            if p == ps2[i]: tot["same"] += 1
            elif abs(wrapclip(math.floor(m[i])) - ps2[i]) == 0 or wrapclip(math.ceil(m[i])) == ps2[i]: tot["off1"] += 1
            else: tot["far"] += 1
    print(how, dict(tot))
