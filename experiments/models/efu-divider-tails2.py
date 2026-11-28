"""N = D + k and N = D - k for k of 1 to 64, 4,000 divisors each, through the EE's FPU (the same
divider, and far quicker to ask): where along the divisor the result changes between the floor
and the floor plus one, to four places. Kept in build/efu/div-tails2.pkl."""
import sys, random, collections, pickle
from fractions import Fraction as Fr
sys.path.insert(0, "experiments/models")
from efu_ask import *
rng = random.Random("div tails 2")
pairs = []
for sign in (1, -1):
    for k in range(1, 65):
        for _ in range(4000):
            D = rng.randrange((1 << 23) + 65, (1 << 24) - 65)
            pairs.append((D + sign * k, D, sign * k))
res = []
for at in range(0, len(pairs), 64000):
    chunk = pairs[at:at + 64000]
    res += ask_fpu("div", [((127 << 23) | (n & 0x7FFFFF), (127 << 23) | (d & 0x7FFFFF)) for n, d, k in chunk])
pickle.dump((pairs, res), open("build/efu/div-tails2.pkl", "wb"))
def runs(k):
    pts = []
    for (n, d, kk), r in zip(pairs, res):
        if kk != k: continue
        q = Fr(n, d); ex = q * ((1 << 23) if q >= 1 else (1 << 24)); fl = int(ex)
        pts.append((d / (1 << 23), ((r & 0x7FFFFF) | 0x800000) - fl))
    pts.sort(); out = []
    for dv, up in pts:
        if out and out[-1][0] == up: out[-1][2] = dv
        else: out.append([up, dv, dv])
    return out
if __name__ == "__main__":
    for k in list(range(1, 17)) + [-1, -2, -3, -4, -5, -6, -7, -8]:
        print("k=%3d:" % k, " ".join("%s<%.4f" % ("U" if u else "d", b) for u, a, b in runs(k)))
