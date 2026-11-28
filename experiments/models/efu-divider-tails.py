import sys, random, collections, pickle
from fractions import Fraction as Fr
sys.path.insert(0, "experiments/models")
from efu_ask import *
rng = random.Random("div tails")
pairs = []
for k in list(range(1, 33)):
    for _ in range(1000):
        D = rng.randrange(1 << 23, (1 << 24) - 64)
        pairs.append((D + k, D, k))
for k in list(range(1, 33)):
    for _ in range(1000):
        D = rng.randrange((1 << 23) + 64, 1 << 24)
        pairs.append((D - k, D, -k))
res = ask_q("div", [((127 << 23) | (n & 0x7FFFFF), (127 << 23) | (d & 0x7FFFFF), 0, 0) for n, d, k in pairs])
pickle.dump((pairs, res), open("build/efu/div-tails.pkl", "wb"))
# For each k: the result relative to the floor, against d
for k in (1, 2, 3, 4, 5, 6, 7, 8, 12, 16, 31, -1, -2, -3, -4, -5, -8):
    pts = []
    for (n, d, kk), r in zip(pairs, res):
        if kk != k: continue
        q = Fr(n, d); ex = q * ((1 << 23) if q >= 1 else (1 << 24)); fl = int(ex)
        pts.append((d / (1 << 23), ((r & 0x7FFFFF) | 0x800000) - fl, float(ex - fl)))
    pts.sort()
    # runs of the same outcome along d
    runs = []; 
    for dv, up, fr in pts:
        if runs and runs[-1][0] == up: runs[-1][2] = dv; runs[-1][3] += 1
        else: runs.append([up, dv, dv, 1])
    print("k=%3d:" % k, "  ".join("%s d %.4f-%.4f (%d)" % ("UP" if u else "dn", a, b, c) for u, a, b, c in runs[:14]), "..." if len(runs) > 14 else "")
