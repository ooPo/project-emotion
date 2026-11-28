import sys, random, collections, pickle
sys.path.insert(0, "experiments/models")
from efu_ask import *
rng = random.Random("div by 1.5")
D = 0xC00000
ns = sorted(rng.sample(range(1 << 23, D), 320000))
res = []
for at in range(0, len(ns), 64000):
    res += ask_fpu("div", [((127 << 23) | (n & 0x7FFFFF), (127 << 23) | (D & 0x7FFFFF)) for n in ns[at:at + 64000]])
pickle.dump((ns, res), open("build/efu/div-by-1.5.pkl", "wb"))
cnt = collections.Counter(); ex = collections.defaultdict(list)
for n, r in zip(ns, res):
    num = n << 24; fl = num // D; rem3 = (num % D) * 3 // D      # fraction in thirds
    up = ((r & 0x7FFFFF) | 0x800000) - fl
    cnt[(rem3, up)] += 1
    if (rem3, up) in ((1, 1), (2, 0)): ex[(rem3, up)].append(fl)
print(sorted(cnt.items()))
for key, v in ex.items():
    print("fraction %d/3, %s: %d cases; the exact quotient's 24 bits:" % (key[0], "rounded up" if key[1] else "left", len(v)))
    for fl in v[:24]: print("   ", format(fl, "024b"))
    print("    last 8 bits:", collections.Counter(format(fl & 255, "08b") for fl in v).most_common(12))
