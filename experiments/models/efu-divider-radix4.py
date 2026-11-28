import sys, random, collections, pickle, concurrent.futures
sys.path.insert(0, "experiments/models")
from efu_ask import *
rng = random.Random("div fixed d radix 4")
Ds = [(1 << 23) + int((x + 0.37) * (1 << 23) / 12) for x in range(12)]
pairs = [(rng.randrange(1 << 23, 1 << 24), D) for D in Ds for _ in range(3000)]
res = ask_fpu("div", [((127 << 23) | (n & 0x7FFFFF), (127 << 23) | (d & 0x7FFFFF)) for n, d in pairs])
by = collections.defaultdict(list)
for (n, d), r in zip(pairs, res): by[d].append((n, (r & 0x7FFFFF) | 0x800000))
P = 1 << 12
def sim(N, D, th):
    """Radix 4, 13 digits from -3 to 3, the digit the number of thresholds (th, in 1/P of d) at or below 4w/d, less 3."""
    r = N; Q = 0                       # r in units where the first 4w is N (so r0 = N/4, kept as 4r)
    v = N                              # v = 4r
    for i in range(13):
        vp = v * P
        dig = -3
        for t in th:
            if vp >= t * D: dig += 1
            else: break
        r = v - dig * D                # new remainder (times 1)
        Q = Q * 4 + dig
        v = 4 * r
    # Q has 24 fraction bits relative to q = N/D
    return Q >> (Q.bit_length() - 24) if Q.bit_length() >= 24 else 0
def fit(D):
    data = by[D][:1500]
    rnd = random.Random(D)
    th = [int((k - 0.5) * P) for k in (-2, -1, 0, 1, 2, 3)]
    def misses(t): return sum(1 for n, w in data if sim(n, D, t) != w)
    best = misses(th)
    for it in range(400):
        i = rnd.randrange(6); step = rnd.choice([-256, -64, -16, -4, 4, 16, 64, 256])
        cand = list(th); cand[i] += step
        lo, hi = (i - 3) * P, (i - 2) * P
        if not lo <= cand[i] <= hi: continue
        if cand != sorted(cand): continue
        m = misses(cand)
        if m <= best: best, th = m, cand
        if best == 0: break
    return D, best, [t / P for t in th], len(data)
with concurrent.futures.ProcessPoolExecutor(12) as pool:
    for D, best, th, n in pool.map(fit, Ds):
        print("d=%.4f misses %d of %d, thresholds (in d): %s" % (D / (1 << 23), best, n, " ".join("%.3f" % t for t in th)))
pickle.dump((pairs, res), open("build/efu/div-fixed-d2.pkl", "wb"))
