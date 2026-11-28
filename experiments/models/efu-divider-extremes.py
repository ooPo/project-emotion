"""How negative and how positive the divider's final remainder gets, from 640,000 random quotients
below 1 through the EE's FPU: the lowest exact fraction it still rounds up from and the highest
it still leaves, which bound the redundancy of its digits."""
import sys, random, collections, pickle
from fractions import Fraction as Fr
sys.path.insert(0, "experiments/models")
from efu_ask import *
rng = random.Random("div extremes")
pairs = []
while len(pairs) < 640000:
    n = rng.getrandbits(23) | 0x800000; d = rng.getrandbits(23) | 0x800000
    if n < d: pairs.append((n, d))
res = []
for at in range(0, len(pairs), 64000):
    res += ask_fpu("div", [((127 << 23) | (n & 0x7FFFFF), (127 << 23) | (d & 0x7FFFFF)) for n, d in pairs[at:at + 64000]])
pickle.dump((pairs, res), open("build/efu/div-below-one.pkl", "wb"))
ups, downs = [], []
hist_up = collections.Counter(); hist_dn = collections.Counter()
for (n, d), r in zip(pairs, res):
    num = n << 24; fl = num // d; frac = (num % d) / d
    up = ((r & 0x7FFFFF) | 0x800000) - fl
    assert up in (0, 1)
    (ups if up else downs).append((frac, n, d))
    (hist_up if up else hist_dn)[int(frac * 32)] += 1
ups.sort(); downs.sort()
print("rounded up from fractions as low as:", [round(x[0], 4) for x in ups[:8]])
print("left alone at fractions as high as:", [round(x[0], 4) for x in downs[-8:]])
print("share rounded up, by fraction in 32nds:")
print(" ".join("%.3f" % (hist_up[b] / max(1, hist_up[b] + hist_dn[b])) for b in range(32)))
