"""An edge's error with the group-of-four offset taken out, bounded over windows of rows.
usage: windows.py <name> <frame> <band> [window]"""
import pickle, sys
name = sys.argv[1]; key = (int(sys.argv[2]), int(sys.argv[3])); window = int(sys.argv[4]) if len(sys.argv) > 4 else 16
rows = [r for r in pickle.load(open(f"build/aa1/{name}-rows.pkl", "rb")) if (r[0], r[1]) == key]
a, b = rows[0][9], rows[0][10]
g = ((min(a[0], b[0]) // 16) + 1) & ~1
print("edge", a, b, "group origin", g)
for at in range(0, 256, window):
    lo, hi = -9, 9
    for r in rows:
        if at <= r[2] < at + window:
            l = float(r[5] - (128 - 128 * r[4])) + ((r[3] - g) % 4) / 16
            lo, hi = max(lo, l), min(hi, l + 1)
    if lo > -9: print(f"  rows {at:3}-{at+window-1:3}: [{lo:+.3f}, {hi:+.3f})" + ("  EMPTY" if lo >= hi else ""))
