"""The Booth rows' loss as one number taken off the exact product (what the emulator does),
with variants of how digits 5 and 7 meet, scored on every kept set of the console's products.
usage: variants.py"""
import importlib.util, pickle
spec = importlib.util.spec_from_file_location("booth", "experiments/models/fpu-mul-booth.py")
booth = importlib.util.module_from_spec(spec); spec.loader.exec_module(booth)

def parts(ma, mb):
    d = booth.digits(mb)
    low = []
    for i in range(6):
        if d[i] == 0: low.append(0); continue
        m = ((abs(d[i]) * ma) << (2 * i)) & 0xFFF
        low.append(m if d[i] > 0 else 0x1000 - m)
    return d, low

def plain(ma, mb):
    d, low = parts(ma, mb)
    return sum(low) + (1 << 14 if d[7] < 0 else 0)

def make(bonus, alone):
    def f(ma, mb):
        d, low = parts(ma, mb)
        lost = sum(low) + (1 << 14 if d[7] < 0 else 0)
        if d[5] < 0 and d[7] < 0 and (not alone or all(x >= 0 for x in d[:5])):
            lost -= bonus(low[5])
        return lost
    return f

VARIANTS = {"plain": plain}
for name, bonus in (("row 7's", lambda l5: 1 << 14), ("both", lambda l5: (1 << 14) + l5), ("both, whole", lambda l5: (1 << 14) + 4096),
                    ("a 1 at 15", lambda l5: 1 << 15)):
    VARIANTS[name + ", 5 and 7 negative"] = make(bonus, False)
    VARIANTS[name + ", and none below"] = make(bonus, True)

def result(a, b, loss):
    ma, mb = (a & 0x7FFFFF) | 0x800000, (b & 0x7FFFFF) | 0x800000
    p = ma * mb - loss(ma, mb)
    e = ((a >> 23) & 255) + ((b >> 23) & 255) - 127
    p, e = (p >> 24, e + 1) if p >> 47 else (p >> 23, e)
    return ((a ^ b) & 0x80000000) | (e << 23) | (p & 0x7FFFFF)

sets = []
pairs, results = pickle.load(open("build/efu/fpu-mul-1.pkl", "rb")); sets.append(("first", pairs, results))
pairs, results, isolated = pickle.load(open("build/efu/fpu-mul-2.pkl", "rb")); sets.append(("at a step", pairs[isolated:], results[isolated:]))
for n in (3, 4, 5):
    _, pairs, results = pickle.load(open(f"build/efu/fpu-mul-{n}.pkl", "rb")); sets.append((f"rows {n}", pairs, results))
print(" " * 40 + "  ".join(f"{n} ({len(p)})" for n, p, _ in sets))
for name, loss in VARIANTS.items():
    print(f"{name:40}" + "  ".join(f"{sum(result(a, b, loss) == r for (a, b), r in zip(p, rs)):12}" for _, p, rs in sets))
