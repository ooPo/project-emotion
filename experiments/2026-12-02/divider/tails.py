"""The small-offset divisions (N = D + k) under a model, beside the console: for each k, where
along the divisor the result turns between the floor (d) and the floor plus one (U).
`model(n, d)` gives the 24-bit quotient; import and call show(model, ks)."""
import collections
ROWS = collections.defaultdict(list)
for line in open("build/divider/tails.txt"):
    n, d, m = map(int, line.split()); ROWS[n - d].append((d, n, m))
for v in ROWS.values(): v.sort()
def floor(n, d): return (n << 24) // d if n < d else (n << 23) // d
def runs(points):
    out = []
    for dv, up in points:
        if out and out[-1][0] == up: out[-1][2] = dv
        else: out.append([up, dv, dv])
    return " ".join("%s<%.4f" % ("U" if u else "d", b / (1 << 23)) for u, a, b in out)
def show(model, ks):
    for k in ks:
        console = [(d, m - floor(n, d)) for d, n, m in ROWS[k]]; ours = [(d, model(n, d) - floor(n, d)) for d, n, m in ROWS[k]]
        bad = sum(a != b for a, b in zip(console, ours))
        print("k=%3d: %4d wrong\n   PS2   %s\n   model %s" % (k, bad, runs(console), runs(ours)))
def carry_save(n, d, a=1, b=-2, c=1, mix=False, one=1, trace=False):
    W = 27; mask = (1 << W) - 1; D = d << 1; ws = n; wc = 0; q = 0; cut = W - 3 - c; ew = 3 + c
    for s in range(25):
        ws = (ws << 1) & mask; wc = (wc << 1) & mask
        e = ((ws >> cut) + (wc >> cut)) & ((1 << ew) - 1)
        if e >> (ew - 1): e -= 1 << ew
        digit = 1 if e >= a else -1 if e < b else 0
        if trace:
            t = (ws + wc) & mask; t -= (t >> (W - 1)) << W
            print("  step %2d: sum %s carry %s  estimate %5.2f  true %9.5f  digit %2d" % (s + 1, format(ws, "027b")[:10], format(wc, "027b")[:10], e / (1 << c), t / (1 << 24), digit))
        x = 0; cin = 0
        if digit == 1: x = ~D & mask; cin = 1
        elif digit == -1: x = D
        if digit or mix:
            if cin and one == 1: x = (x + 1) & mask; cin = 0
            ws, wc = (ws ^ wc ^ x) & mask, ((((ws & wc) | (ws & x) | (wc & x)) << 1) | cin) & mask
        q = 2 * q + digit
    while q >= 1 << 24: q >>= 1
    return q
if __name__ == "__main__":
    show(carry_save, [1, 2, 3, 4, -1, -2, -3])
