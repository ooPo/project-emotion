import pickle, collections, itertools, concurrent.futures
ns, res = pickle.load(open("build/efu/div-by-1.5.pkl", "rb"))
D = 0xC00000
SAMP = [(n, (r & 0x7FFFFF) | 0x800000) for n, r in zip(ns, res)][::4]
def run(N, D, F, cutbits, A, B, zero_mix, cin_mode, half, I=4):
    W = F + I; MASK = (1 << W) - 1; cut = F - cutbits; EW = I + cutbits
    d = D << (F - 23); v0 = N << (F - 23); steps = 24
    if half: v0 >>= 1; steps = 25
    ws = v0; wc = 0; Q = 0
    for i in range(steps):
        ws = (ws << 1) & MASK; wc = (wc << 1) & MASK
        e = ((ws >> cut) + (wc >> cut)) & ((1 << EW) - 1)
        if e >> (EW - 1): e -= 1 << EW
        q = 1 if e >= A else (-1 if e < B else 0)
        if q == 1: x = (~d) & MASK; cin = 1
        elif q == -1: x = d; cin = 0
        else: x = 0; cin = 0
        if q != 0 or zero_mix:
            s_ = ws ^ wc ^ x
            c_ = ((ws & wc) | (ws & x) | (wc & x)) << 1
            if cin_mode == 0: c_ |= cin
            elif cin_mode == 1: s_ += 0; c_ |= cin          # same
            elif cin_mode == 2 and cin:                     # the +1 folded in exactly (as if two's complement were formed first)
                x2 = (x + 1) & MASK; s_ = ws ^ wc ^ x2; c_ = ((ws & wc) | (ws & x2) | (wc & x2)) << 1
            ws, wc = s_ & MASK, c_ & MASK
        Q = 2 * Q + q
    return Q >> (Q.bit_length() - 24) if Q.bit_length() >= 24 else 0
def score(args):
    tp = fp = fn = 0
    for n, w in SAMP:
        got = run(n, D, *args)
        num = n << 24; fl = num // D; third = (num % D) * 3 // D
        normal = fl + (1 if third == 2 else 0)
        actual_ex = w != normal; model_ex = got != normal
        tp += actual_ex and model_ex and got == w; fp += model_ex and not actual_ex; fn += actual_ex and not (model_ex and got == w)
    return (fp + fn, tp, fp, fn), args
jobs = []
for F in (24, 25, 26):
    for cutbits in (1, 2, 3):
        u = 1 << cutbits
        for A in range(u // 2, u + 1):
            for B in (-u, -u - 1, -u + 1) if cutbits > 1 else (-2, -1, -3):
                for zero_mix in (True, False):
                    for cin_mode in (0, 2):
                        for half in (True,):
                            jobs.append((F, cutbits, A, B, zero_mix, cin_mode, half))
with concurrent.futures.ProcessPoolExecutor(15) as pool:
    out = sorted(pool.map(score, jobs, chunksize=2))
print(len(SAMP), "samples;", sum(1 for n, w in SAMP if 1) , "jobs", len(jobs))
for r in out[:14]: print("wrong %d (found %d, extra %d, missed %d)" % r[0], "F %d cut %d A %d B %d mix %s cin %d half %s" % r[1])
