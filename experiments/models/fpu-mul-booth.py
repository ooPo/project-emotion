"""MUL.S on the console against a model of a truncated Booth multiplier.

The console's products aren't the exact ones cut to 24 bits: with 1.0 as the first operand
2,957 of 3,000 are one step low, with it second none are, and of random pairs one in a
thousand is. VU1's MUL does the same (398 of 400 with 1.0 first), so it's one multiplier.

The model: the second operand's mantissa is recoded in radix-4 Booth digits, -2 to 2, lowest
first. Each digit's row is the first operand's mantissa times its size, shifted to the digit's
place; a negative digit's row is the complement of that, from its own lowest column, with a 1
to add at that column. Columns below 12 are dropped from every row, the 1s of digits 0 to 5
with them, and digit 7's 1 is missing though its column is kept. The rows are summed and the
top 24 bits taken.

The model isn't the whole of it: of the pairs just above a step it gives 38,538 of 40,000.
Where it's wrong the console mostly lost less than the model when digit 7 is negative, and a
little more (up to 2^13 of the 47-bit product) otherwise. In the emulator since 2026-12-02, as
a fit (ps2_float::multiplier_loss).
fpu-mul-rows.py takes it further, a few rows at a time.

Data, asked of the console through efu_ask.ask_fpu("mul", ...) by ask() below when missing:
  build/efu/fpu-mul-1.pkl  1.0 * x, x * 1.0, random pairs, operands of one bit or a run of ones
  build/efu/fpu-mul-2.pkl  a negative digit at each place alone, and 40,000 pairs whose exact
                           product is within 1/64 of a step above one, where dropped work shows
Which digits lose their 1 was read straight off the first of the second set: places 0 to 5 and
7 give a step low with 1.0 first, 6 and 8 to 10 don't.
"""
import os, pickle, random, sys

def ask():
    """Asks the console (192.168.1.251, through ps2link) for both sets."""
    sys.path.insert(0, "experiments/models")
    import efu_ask
    one = 0x3F800000
    r = random.Random(7)
    rnd = lambda: (r.getrandbits(1) << 31) | ((100 + r.randrange(56)) << 23) | r.getrandbits(23)
    xs = [one | r.getrandbits(23) for _ in range(3000)]
    pairs = [(one, x) for x in xs] + [(x, one) for x in xs] + [(rnd(), rnd()) for _ in range(20000)]
    for _ in range(4000):
        a = one | (1 << r.randrange(23)) if r.random() < .5 else one | ((1 << r.randrange(1, 24)) - 1)
        pairs.append((a, one | r.getrandbits(23)))
        pairs.append((one | r.getrandbits(23), a))
    pickle.dump((pairs, efu_ask.ask_fpu("mul", pairs)), open("build/efu/fpu-mul-1.pkl", "wb"))
    r = random.Random(11)
    alone = []
    for i in range(11):
        alone += [(one, one | (3 << (2 * i))), (one, one | (2 << (2 * i))), (one | (3 << (2 * i)), one)]
    near = []
    while len(near) < 40000:  # for an odd ma, mb = k / ma modulo 2^23 makes the product's low bits k
        ma = r.getrandbits(23) | 0x800001
        mb = (r.getrandbits(17) * pow(ma, -1, 1 << 23)) & 0x7FFFFF
        near.append((one | (ma & 0x7FFFFF), one | mb))
    pairs = alone + near
    pickle.dump((pairs, efu_ask.ask_fpu("mul", pairs), len(alone)), open("build/efu/fpu-mul-2.pkl", "wb"))

def digits(m):
    """Radix-4 Booth digits of a 24-bit mantissa, lowest first."""
    out, prev = [], 0
    for i in range(0, 26, 2):
        b0, b1 = (m >> i) & 1, (m >> (i + 1)) & 1
        out.append(b0 + prev - 2 * b1)
        prev = b1
    return out

def exact(a, b):
    ma, mb = (a & 0x7FFFFF) | 0x800000, (b & 0x7FFFFF) | 0x800000
    p = ma * mb
    e = ((a >> 23) & 255) + ((b >> 23) & 255) - 127
    p, e = (p >> 24, e + 1) if p >> 47 else (p >> 23, e)
    return ((a ^ b) & 0x80000000) | (e << 23) | (p & 0x7FFFFF)

def model(a, b, cut=12, missing=(7,)):
    ma, mb = (a & 0x7FFFFF) | 0x800000, (b & 0x7FFFFF) | 0x800000
    total = 0
    for i, d in enumerate(digits(mb)):
        if d == 0:
            continue
        row = (abs(d) * ma) << (2 * i)
        if d > 0:
            total += (row >> cut) << cut
        else:
            total += ((-row - (1 << (2 * i))) >> cut) << cut
            if 2 * i >= cut and i not in missing:
                total += 1 << (2 * i)
    e = ((a >> 23) & 255) + ((b >> 23) & 255) - 127
    total, e = (total >> 24, e + 1) if total >> 47 else (total >> 23, e)
    return ((a ^ b) & 0x80000000) | (e << 23) | (total & 0x7FFFFF)

if __name__ == "__main__":
    if not os.path.exists("build/efu/fpu-mul-2.pkl"):
        ask()
    pairs, results = pickle.load(open("build/efu/fpu-mul-1.pkl", "rb"))
    parts = [("1.0 * x", 0, 3000), ("x * 1.0", 3000, 6000), ("random pairs", 6000, 26000),
             ("one bit, or a run of ones", 26000, len(pairs))]
    for name, lo, hi in parts:
        n = hi - lo
        right = sum(model(*pairs[i]) == results[i] for i in range(lo, hi))
        plain = sum(exact(*pairs[i]) == results[i] for i in range(lo, hi))
        print(f"{name:28} the model {right:6} of {n}, the exact product cut {plain:6}")
    pairs, results, isolated = pickle.load(open("build/efu/fpu-mul-2.pkl", "rb"))
    n = len(pairs) - isolated
    right = sum(model(*pairs[i]) == results[i] for i in range(isolated, len(pairs)))
    plain = sum(exact(*pairs[i]) == results[i] for i in range(isolated, len(pairs)))
    print(f"{'within 1/64 above a step':28} the model {right:6} of {n}, the exact product cut {plain:6}")
