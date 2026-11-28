import pickle, collections, re
ns, res = pickle.load(open("build/efu/div-by-1.5.pkl", "rb"))
D = 0xC00000
rows = []
for n, r in zip(ns, res):
    num = n << 24; fl = num // D; third = (num % D) * 3 // D
    if third != 1: continue
    rows.append((format(fl, "024b"), ((r & 0x7FFFFF) | 0x800000) - fl))
print(len(rows), "with fraction 1/3;", sum(u for _, u in rows), "rounded up")
# the length of the run, counted back from the end, in which "00" never appears
def clean_run(bits):
    m = 0
    for i in range(len(bits) - 1, 0, -1):
        if bits[i] == "0" and bits[i - 1] == "0": break
        m += 1
    return m + 1
by = collections.defaultdict(lambda: [0, 0])
for bits, up in rows: by[clean_run(bits)][up] += 1
print("by the length of the final run without 00: left / rounded up")
for k in sorted(by): print("  %2d: %6d %5d" % (k, by[k][0], by[k][1]))
# among long clean runs, what distinguishes?
ex = [b for b, u in rows if u]; no = [b for b, u in rows if not u and clean_run(b) >= 14]
print("rounded up, last 16 bits:"); [print("   ", b[-16:]) for b in ex[:12]]
print("left, with a clean run of 14 or more, last 16 bits:"); [print("   ", b[-16:]) for b in no[:12]]
# count of zeros / positions of zeros parity in the last 14 bits
def feat(b):
    s = b[-14:]; zeros = [i for i, c in enumerate(s) if c == "0"]
    return (len(zeros), tuple(z % 2 for z in zeros))
fe = collections.defaultdict(lambda: [0, 0])
for b, u in rows:
    if clean_run(b) >= 14: fe[len([c for c in b[-14:] if c == "0"])][u] += 1
print("clean run >= 14, by the number of zeros in the last 14 bits:", {k: v for k, v in sorted(fe.items())})
