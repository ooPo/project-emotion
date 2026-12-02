"""EEXP on the console over 6,000 inputs: random from 0 to 8, and more from 0 to 1/2 and at
small powers of two, where the series' first terms are exact. Writes "x result" in hex.
usage: ask-eexp.py  ->  build/efu/eexp.txt"""
import sys, random
sys.path.insert(0, "experiments/models")
from efu_ask import *
rng = random.Random("eexp orders")
xs = [f(rng.uniform(0, 8)) for _ in range(3000)] + [f(rng.uniform(0, 0.5)) for _ in range(2000)]
xs += [f(2.0 ** -k) for k in range(0, 24)] + [f(k / 16) for k in range(1, 129)]
xs += [f(rng.uniform(0, 8)) for _ in range(6000 - len(xs))]
res = ask("eexp", [(x, x, x, x) for x in xs])
with open("build/efu/eexp.txt", "w") as out:
    for x, r in zip(xs, res): out.write("%08x %08x\n" % (x, r))
print(len(xs))
