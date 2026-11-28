"""The IPU's inverse DCT, as fitted to the idct- suites on 2026-11-28, against every kept sample.

Both passes are the same piece of distributed arithmetic. For each output x of 0 to 3 there are
two tables of 16 words, one for the even inputs (0, 2, 4, 6) and one for the odd (1, 3, 5, 7): the
entry for a set of inputs is the sum of their weights, cos((2x + 1) u pi / 16) / sqrt(2) and 1/2
for u of 0, rounded to 14 bits after it's summed, and negated for the odd tables of x of 1 and
3. A sum is made a bit of the inputs at a time, adding the entry for the inputs with that bit
set, the sign bits' entry subtracted. The even sum E and the odd sum O are each cut (floored) to
6 fraction bits, and outputs x and 7 - x are E + O and E - O, the other way round where O was
negated. The first pass, down the columns, rounds that to 4 fraction bits, in 17 bits, which a
value past them wraps in, and then holds it to 16; the second, along the rows, halves it and rounds to a whole number, halves up."""
import pickle, math, collections, sys
EVEN, ODD = (0, 2, 4, 6), (1, 3, 5, 7)
def weight(x, u): return 0.5 if u == 0 else math.cos((2 * x + 1) * u * math.pi / 16) / math.sqrt(2)
def table(x, inputs, sign):
    return [math.floor(sign * sum(weight(x, u) for i, u in enumerate(inputs) if mask >> i & 1) * 16384 + 0.5)
            for mask in range(16)]
TABLES = [(table(x, EVEN, 1), table(x, ODD, -1 if x in (1, 3) else 1)) for x in range(4)]
def wrapclip(v): return max(-256, min(255, ((v + 512) & 1023) - 512))
def summed(entries, values):
    total = 0
    for bit in range(16):
        mask = sum(((v >> bit) & 1) << i for i, v in enumerate(values))
        total += (-entries[mask] if bit == 15 else entries[mask]) << bit
    return total
def onepass(v, shift, final, limit=None):
    out = [0] * 8
    for x in range(4):
        e = summed(TABLES[x][0], [v[u] for u in EVEN]) >> shift
        o = summed(TABLES[x][1], [v[u] for u in ODD]) >> shift
        plus, minus = (e - o, e + o) if x in (1, 3) else (e + o, e - o)
        out[x] = (plus + (1 << (final - 1))) >> final; out[7 - x] = (minus + (1 << (final - 1))) >> final
    if limit:  # Past 17 bits the value wraps, before it's held to 16
        out = [max(-limit, min(limit - 1, ((t + 2 * limit) & (4 * limit - 1)) - 2 * limit)) for t in out]
    return out
def idct(f):
    cols = [onepass([f[v * 8 + u] for v in range(8)], 8, 2, 32768) for u in range(8)]
    return [t for y in range(8) for t in onepass([cols[u][y] for u in range(8)], 12, 7)]
if __name__ == "__main__":
    sets = dict(pickle.load(open("build/ipu-idct.pkl", "rb")))
    for name, f, ps2, pix in pickle.load(open("build/ipu-blocks.pkl", "rb")): sets.setdefault(name, []).append((f, ps2))
    grand = [0, 0]
    for name, rows in sets.items():
        bad = far = blocks = 0
        for f, p in rows:
            o = idct(f); wrong = [i for i in range(64) if wrapclip(o[i]) != p[i]]
            bad += len(wrong); blocks += bool(wrong); far += sum(1 for i in wrong if abs(wrapclip(o[i]) - p[i]) > 1)
        grand[0] += bad; grand[1] += len(rows) * 64
        print(f"{name:22} {bad:6} of {len(rows) * 64:7} samples differ ({far} by more than 1), in {blocks} of {len(rows)} blocks")
    print("all:", grand[0], "of", grand[1])
