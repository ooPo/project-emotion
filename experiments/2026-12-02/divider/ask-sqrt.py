"""Ask the console's FPU for square roots of random mantissas at both parities of exponent,
and write them as text: "m odd r", the mantissa with its top bit, whether the exponent is odd,
and the console's root's mantissa.  usage: ask-sqrt.py  ->  build/divider/sqrt.txt"""
import sys, random
sys.path.insert(0, "experiments/models")
from efu_ask import *
rng = random.Random("divider sqrt")
rows = [(rng.randrange(1 << 23, 1 << 24), rng.randrange(2)) for _ in range(128000)]
res = []
for at in range(0, len(rows), 64000):
    res += ask_fpu("sqrt", [(((127 + odd) << 23) | (m & 0x7FFFFF), ((127 + odd) << 23) | (m & 0x7FFFFF)) for m, odd in rows[at:at + 64000]])
with open("build/divider/sqrt.txt", "w") as f:
    for (m, odd), r in zip(rows, res): f.write(f"{m} {odd} {(r & 0x7FFFFF) | 0x800000}\n")
print(len(rows))
