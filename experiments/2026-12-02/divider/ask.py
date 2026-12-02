"""Ask the console's FPU (the same divider) for reciprocals and for numerators of few bits,
which random pairs hardly hold, and write them as text for the fits.
usage: ask.py  ->  build/divider/recip.txt, build/divider/short.txt"""
import sys, random
sys.path.insert(0, "experiments/models")
from efu_ask import *
rng = random.Random("divider recip")
F = lambda m: (127 << 23) | (m & 0x7FFFFF)
M = lambda r: (r & 0x7FFFFF) | 0x800000
def write(name, pairs):
    res = ask_fpu("div", [(F(n), F(d)) for n, d in pairs])
    with open(f"build/divider/{name}.txt", "w") as f:
        for (n, d), r in zip(pairs, res): f.write(f"{n} {d} {M(r)}\n")
    print(name, len(pairs))
write("recip", [(1 << 23, rng.randrange((1 << 23) + 1, 1 << 24)) for _ in range(64000)])
# numerators with only their top few bits set: 2 to 8 bits
write("short", [((rng.randrange(1 << (b - 1), 1 << b)) << (24 - b), rng.randrange((1 << 23) + 1, 1 << 24))
                for b in range(2, 10) for _ in range(8000)])
