import pickle, math, collections, itertools
from fractions import Fraction
rows = pickle.load(open("build/ipu-pairs.pkl", "rb"))
ZZ = [0,1,8,16,9,2,3,10,17,24,32,25,18,11,4,5,12,19,26,33,40,48,41,34,27,20,13,6,7,14,21,28,
      35,42,49,56,57,50,43,36,29,22,15,23,30,37,44,51,58,59,52,45,38,31,39,46,53,60,61,54,47,55,62,63]
def coeffs(pairs):
    c = [0] * 64
    for pos, level in pairs:
        c[ZZ[pos]] = max(-2048, min(2047, 2 * level + (1 if level > 0 else -1)))
    if sum(c) % 2 == 0: c[63] ^= 1
    return c
def wrapclip(v): w = ((v + 512) & 1023) - 512; return max(-256, min(255, w))
blocks = {}
for n, pr, i, e, p, m in rows:
    blocks.setdefault((n, pr), {})[i] = p
items = [(coeffs(list(pr)), samples) for (n, pr), samples in blocks.items()]
def cut(v, bits, mode):  # integer v scaled by 2^bits -> keep `bits` fewer
    if bits <= 0: return v << -bits
    if mode == "t": return v >> bits                    # floor
    if mode == "r": return (v + (1 << (bits - 1))) >> bits   # round half up
    if mode == "z": return -((-v) >> bits) if v < 0 else v >> bits
results = []
for B in range(10, 17):
    C = [[round((math.sqrt(0.5) if u == 0 else 1) * math.cos((2*x+1)*u*math.pi/16) / 2 * (1 << B)) for u in range(8)] for x in range(8)]
    for F in range(0, 9):          # fraction bits kept between passes
        for mid in "trz":
            for fin in "trz":
                for order in ("rows", "cols"):
                    bad = 0
                    for c, samples in items:
                        # first pass along u (rows) or v (cols)
                        inter = [[0]*8 for _ in range(8)]
                        for a in range(8):
                            line = [c[a*8+u] for u in range(8)] if order == "rows" else [c[u*8+a] for u in range(8)]
                            if not any(line): continue
                            for x in range(8):
                                inter[a][x] = cut(sum(C[x][u]*line[u] for u in range(8)), B - F, mid)
                        for i, p in samples.items():
                            y, x = divmod(i, 8)
                            if order == "rows":
                                acc = sum(C[y][v] * inter[v][x] for v in range(8))
                            else:
                                acc = sum(C[x][v] * inter[v][y] for v in range(8))
                            val = cut(acc, B + F, fin)
                            bad += wrapclip(val) != p
                            if bad > 400: break
                        if bad > 400: break
                    results.append((bad, B, F, mid, fin, order))
results.sort()
print(results[:12])
