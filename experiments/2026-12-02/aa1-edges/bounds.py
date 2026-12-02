"""If the console's coverage is floor(exact + e), each row bounds e: prints, for an edge, the
tightest bounds over windows of rows, to show how e moves along the edge.
usage: bounds.py <name> <frame> <band> [window]"""
import pickle, sys, math
rows = pickle.load(open(f"build/aa1/{sys.argv[1]}-rows.pkl", "rb"))
key = (int(sys.argv[2]), int(sys.argv[3])); window = int(sys.argv[4]) if len(sys.argv) > 4 else 16
v = [r for r in rows if (r[0], r[1]) == key]
print("edge", v[0][9], v[0][10])
for at in range(0, 256, window):
    lo, hi = -9, 9
    for r in v:
        if at <= r[2] < at + window:
            exact = 128 - 128 * r[4]
            l, h = r[5] - exact, r[5] + 1 - exact      # e in [l, h)
            lo, hi = max(lo, float(l)), min(hi, float(h))
    print(f"  rows {at:3}-{at+window-1:3}: e in [{lo:+.3f}, {hi:+.3f})" + ("  EMPTY" if lo >= hi else ""))
