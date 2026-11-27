import sys, math
from fractions import Fraction
exec(open("experiments/models/lod-offsets.py").read().split("results = []")[0])
for scale in (8, 12, 16, 20):
    built = {}; right = 0
    for x, y, v, k, L, want in pix:
        if id(v) not in built:
            vv = [(p[0], p[1], (round(p[3] * 2**scale), 0, 0, 0)) for p in v]
            built[id(v)] = c.block_model(vv, None, 0)
        q = built[id(v)](x, y) / 2**scale
        if q <= 0: continue
        lod = k / 16 - math.log2(q) * (1 << L)
        right += min(6, max(0, math.floor(lod + 0.5))) == want
    print(f"Q by colour's rule at 2^-{scale}: {100 * right / len(pix):.2f}%")
