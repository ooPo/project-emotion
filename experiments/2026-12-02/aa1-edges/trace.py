"""Row by row along one edge: the console's coverage, the exact coverage, and where the
console's x must be, in 1/4096 of a pixel past the fringe column's centre.
usage: trace.py <name> <frame> <band> [first row] [rows]"""
import pickle, sys
name, key = sys.argv[1], (int(sys.argv[2]), int(sys.argv[3]))
first = int(sys.argv[4]) if len(sys.argv) > 4 else 0; count = int(sys.argv[5]) if len(sys.argv) > 5 else 60
v = [r for r in pickle.load(open(f"build/aa1/{name}-rows.pkl", "rb")) if (r[0], r[1]) == key]
a, b = v[0][9], v[0][10]; g = ((min(a[0], b[0]) // 16) + 1) & ~1
print("edge", a, b, "group origin", g)
for frame, band, y, px, d, p, e, inner, outer, a_, b_ in v:
    if not first <= y < first + count: continue
    k2 = 2 * ((px - g) % 4)
    A = 4096 - k2 - 32 * p          # floor(4096 (x - px)) is in (A - 32, A]
    print(f"  y={y:3} px={px} cov={p:3} exact {float(128 - 128 * d):8.3f}  exact x {float(4096 * d):9.3f}  console's x in [{A - 31}, {A}]")
