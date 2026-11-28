"""The table behind the GS's 1/Q, read off the console: for each of the 128 places Q's mantissa
can sit on an entry, 1 + i/128, 384 values of S, and the 16-bit whole number that gives the U
the console drew for every one. S and Q share an exponent and each keeps 15 bits from its first
(stq_grid.py); U is the product of S and the entry, rounded down. Writes the entries to
build/gs-ask/q-table.pkl and prints them."""
import sys, random, importlib, pickle
from fractions import Fraction
from math import floor
sys.path.insert(0, "experiments/models")
sg = importlib.import_module("stq_grid")
from sprite_steps import red_of
def exponent(x): return (sg.bits(x) >> 23 & 255) - 127
def samples():
    out = {i: [] for i in range(128)}
    for seed, top in (("q table", 1.999), ("q table 2", None), ("q table 3", None)):
        rng = random.Random(seed); pairs = []
        for i in range(128):
            q = sg.f32(1 + i / 128)
            if top: pairs += [(sg.f32(rng.randrange(1 << 13, 1 << 15) / 16384 * top), q) for _ in range(128)]
            else: pairs += [(sg.f32(rng.randrange(1 << 14, 1 << 15) / 16384), q) for _ in range(128)]      # 1 to 2: all 15 bits
        reds = sg.ask(pairs)
        for k, ((s, q), red) in enumerate(zip(pairs, reds)):
            e = max(exponent(s), 0); unit = Fraction(2) ** (e - 14); S = floor(Fraction(s) / unit) * unit
            out[k // 128].append((S * 1024, red))
    return out
def entries():
    table = []
    for i, cons in samples().items():
        exact = Fraction(1 << 16) / (1 + Fraction(i, 128))
        def fits(val): return sum(1 for n, red in cons if red_of(floor(n * val / (1 << 16))) == red)
        scored = [(fits(v), v) for v in range(floor(exact) - 4, floor(exact) + 4)]
        top = max(scored)[0]
        table.append([v for f, v in scored if f == top] + [top, len(cons)])
    return table
if __name__ == "__main__":
    table = entries(); pickle.dump(table, open("build/gs-ask/q-table.pkl", "wb"))
    unsure = 0
    for i, row in enumerate(table):
        *values, top, n = row; exact = float(Fraction(1 << 16) / (1 + Fraction(i, 128)))
        unsure += len(values) != 1 or top != n
        print("entry %3d: %s (fits %d of %d); 2^16 / (1 + i/128) = %.3f%s" % (i, values, top, n, exact, "" if len(values) == 1 and top == n else "   <- not pinned"))
    print(unsure, "entries not pinned")
