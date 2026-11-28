import sys, random, collections, pickle
sys.path.insert(0, "experiments/models")
from efu_ask import *
rng = random.Random("div fixed d")
Ds = [(1 << 23) + int(x * (1 << 23) / 40) + rng.randrange(1, 4000) for x in range(40)]
pairs = [(rng.randrange(1 << 23, D), D) for D in Ds for _ in range(500)]
res = ask_q("div", [((127 << 23) | (n & 0x7FFFFF), (127 << 23) | (d & 0x7FFFFF), 0, 0) for n, d in pairs])
pickle.dump((pairs, res), open("build/efu/div-fixed-d.pkl", "wb"))
def sim(N, D, tp, tm, P=4096):
    """The one-bit automaton: b = whether the quotient so far is one too many. tp, tm: thresholds on 2w in
    units of D/P (so tp/P is T+/d). Returns the 24-bit quotient (for N < D)."""
    w = N; b = 0; Q = 0                       # q = N/D in (0.5, 1); step i produces bit 2^-i
    r = N                                     # r/D = frac_i - b... track the true remainder
    for i in range(24):
        r2 = 2 * r                            # 2w in units where D is D
        if r2 * P >= tp * D: dig = 1
        elif r2 * P < -tm * D: dig = -1
        else: dig = 0
        r = r2 - dig * D; Q = 2 * Q + dig
    return Q
by = collections.defaultdict(list)
for (n, d), r in zip(pairs, res): by[d].append((n, (r & 0x7FFFFF) | 0x800000))
print("for each divisor: the best thresholds (as fractions of d), and how many of 500 they miss")
for D in Ds:
    best = []
    for tp in range(1024, 4097, 64):
        for tm in range(1024, 4097, 64):
            bad = sum(1 for n, w in by[D] if sim(n, D, tp, tm) != w)
            best.append((bad, tp / 4096, tm / 4096))
    best.sort()
    zero = [b for b in best if b[0] == best[0][0]]
    d = D / (1 << 23)
    print("d=%.4f  misses %3d  T+/d in [%.3f, %.3f] (T+ %.3f..%.3f)  T-/d in [%.3f, %.3f] (T- %.3f..%.3f)" % (d, best[0][0], min(z[1] for z in zero), max(z[1] for z in zero), min(z[1] for z in zero) * d, max(z[1] for z in zero) * d, min(z[2] for z in zero), max(z[2] for z in zero), min(z[2] for z in zero) * d, max(z[2] for z in zero) * d))
