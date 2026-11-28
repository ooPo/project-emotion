import pickle, collections
pairs, res = pickle.load(open("build/efu/div-random.pkl", "rb"))
want = [((r & 0x7FFFFF) | 0x800000) for r in res]
def norm(Q):
    return Q >> (Q.bit_length() - 24)
for n in range(23, 29):
    for c4 in range(0, 9):                    # the constant added, in quarters of 2^-n
        neither = both = lo = hi = 0
        for (N, D), w in zip(pairs[:20000], want):
            num = N << n; fl = num // D
            a = norm(fl * 4 + c4) == w; b = norm((fl + 1) * 4 + c4) == w
            if num % D == 0: b = a
            neither += not (a or b); both += a and b; lo += a and not b; hi += b and not a
        if neither < 50: print("n=%d c=%d/4: neither %d, either %d, only floor %d, only floor+1 %d" % (n, c4, neither, both, lo, hi))
