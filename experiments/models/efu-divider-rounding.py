import sys, random, collections, pickle
from fractions import Fraction as Fr
sys.path.insert(0, "experiments/models")
from efu_ask import *
rng = random.Random("div random big")
pairs = [(rng.getrandbits(23) | 0x800000, rng.getrandbits(23) | 0x800000) for _ in range(60000)]
res = ask_q("div", [((127 << 23) | (n & 0x7FFFFF), (127 << 23) | (d & 0x7FFFFF), 0, 0) for n, d in pairs])
pickle.dump((pairs, res), open("build/efu/div-random.pkl", "wb"))
by = {True: collections.defaultdict(collections.Counter), False: collections.defaultdict(collections.Counter)}
for (n, d), r in zip(pairs, res):
    q = Fr(n, d); big = q >= 1
    ex = q * ((1 << 23) if big else (1 << 24)); fl = int(ex); frac = float(ex - fl)
    by[big][int(frac * 20)][((r & 0x7FFFFF) | 0x800000) - fl] += 1
for big in (True, False):
    print("quotient", ">= 1" if big else "< 1", ": share rounded up by the exact fraction (20ths), and other outcomes")
    print("  " + " ".join("%.2f" % (by[big][b][1] / max(1, sum(by[big][b].values()))) for b in range(20)))
    print("  others:", {b: {k: v for k, v in by[big][b].items() if k not in (0, 1)} for b in range(20) if any(k not in (0, 1) for k in by[big][b])})
