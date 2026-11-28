import pickle, collections, sys
src = open("experiments/models/efu-divider-carry-save-fit.py").read().split("def score")[0]
exec(src)
def clean_run(bits):
    m = 0
    for i in range(len(bits) - 1, 0, -1):
        if bits[i] == "0" and bits[i - 1] == "0": break
        m += 1
    return m + 1
for args in ((24, 2, 3, -4, False, 0, True), (24, 2, 3, -4, True, 0, True), (24, 1, 1, -2, True, 0, True), (24, 1, 1, -2, False, 0, True), (24, 3, 6, -8, True, 0, True)):
    by = collections.defaultdict(lambda: [0, 0, 0]); other = 0
    for n, w in SAMP:
        num = n << 24; fl = num // D; third = (num % D) * 3 // D
        got = run(n, D, *args)
        if third != 1:
            other += got != w; continue
        k = clean_run(format(fl, "024b"))
        by[k][0] += 1; by[k][1] += (w == fl + 1); by[k][2] += (got == fl + 1)
    print(args, "wrong elsewhere:", other)
    print("   run: n / PS2 up / model up:", "  ".join("%d: %d/%d/%d" % (k, *by[k]) for k in sorted(by)))
