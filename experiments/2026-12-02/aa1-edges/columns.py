"""Bounds the error e (console's coverage = floor(exact + e)) over each run of rows an edge
spends beside one fringe column, and lists the runs: is e a property of the column?"""
import pickle, sys, collections
rows = pickle.load(open(f"build/aa1/{sys.argv[1]}-rows.pkl", "rb"))
runs = collections.OrderedDict()
for r in rows:
    k = (r[0], r[1], r[3])
    exact = 128 - 128 * r[4]; l = float(r[5] - exact)
    lo, hi, n, y0, _ = runs.get(k, (-9, 9, 0, r[2], r[2]))
    runs[k] = (max(lo, l), min(hi, l + 1), n + 1, y0, r[2])
empty = sum(1 for lo, hi, *_ in runs.values() if lo >= hi)
print(len(runs), "runs,", empty, "with no single e")
pickle.dump(runs, open(f"build/aa1/{sys.argv[1]}-runs.pkl", "wb"))
mids = collections.defaultdict(list)
for (f, b, px), (lo, hi, n, y0, y1) in runs.items():
    if n >= 12 and lo < hi: mids[px % 16].append((lo + hi) / 2)
for k in sorted(mids): print(f"  px mod 16 = {k:2}: n={len(mids[k]):3} mid e mean {sum(mids[k])/len(mids[k]):+.3f} min {min(mids[k]):+.3f} max {max(mids[k]):+.3f}")
for (f, b, px), (lo, hi, n, y0, y1) in list(runs.items())[:40]:
    print(f"f{f} b{b} px={px:3} rows {y0:3}-{y1:3} e in [{lo:+.3f},{hi:+.3f})", "EMPTY" if lo >= hi else "")
