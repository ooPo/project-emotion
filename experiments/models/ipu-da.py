import pickle, math
exec(open("experiments/models/ipu-fit.py").read().split("results = []")[0])
basis = [[[(math.sqrt(0.5) if u == 0 else 1) * (math.sqrt(0.5) if v == 0 else 1) *
           math.cos((2*x+1)*u*math.pi/16) * math.cos((2*y+1)*v*math.pi/16) / 4
           for u in range(8) for v in []] for x in range(8)] for y in range(8)]
def b(x, y, k):
    v, u = divmod(k, 8)
    return ((math.sqrt(0.5) if u == 0 else 1) * (math.sqrt(0.5) if v == 0 else 1) *
            math.cos((2*x+1)*u*math.pi/16) * math.cos((2*y+1)*v*math.pi/16) / 4)
B = {(x, y, k): b(x, y, k) for x in range(8) for y in range(8) for k in range(64)}
res = []
for F in range(0, 16):
    for cmode in ("floor", "round", "trunc", "basis"):
        for fin in ("halfup", "away"):
            bad = 0
            for c, samples in items:
                nz = [k for k in range(64) if c[k]]
                for i, p in samples.items():
                    y, x = divmod(i, 8)
                    if cmode == "basis":   # the basis rounded to F bits, then exact products
                        total = sum(c[k] * round(B[(x, y, k)] * (1 << F)) for k in nz) / (1 << F)
                    else:
                        parts = [c[k] * B[(x, y, k)] * (1 << F) for k in nz]
                        f = {"floor": math.floor, "round": lambda z: math.floor(z + 0.5), "trunc": math.trunc}[cmode]
                        total = sum(f(z) for z in parts) / (1 << F)
                    v = math.floor(total + 0.5) if fin == "halfup" else int(math.copysign(math.floor(abs(total) + 0.5), total))
                    bad += wrapclip(v) != p
            res.append((bad, F, cmode, fin))
res.sort(); print(res[:10])
