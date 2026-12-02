"""The real-valued residual u = (128 - 128 d) - console's coverage along the edges of
build/aa1/<name>-rows.pkl: its range, and how it moves with the row and the slope."""
import pickle, sys, collections
rows = pickle.load(open(f"build/aa1/{sys.argv[1]}-rows.pkl", "rb"))
us = []
for frame, band, y, px, d, p, e, inner, outer, a, b in rows:
    u = float(128 - 128 * d) - p
    us.append((u, y, a, b, frame, band, p))
print("u range", min(u[0] for u in us), max(u[0] for u in us))
hist = collections.Counter(int(u[0] * 4 // 1) / 4 for u in us); print(sorted(hist.items()))
# by edge: min and max of u, with the slope in sixteenths per row and the rows of the extremes
by = collections.defaultdict(list)
for u in us: by[(u[4], u[5])].append(u)
for k in sorted(by)[:48]:
    v = by[k]; a, b = v[0][2], v[0][3]
    lo = min(v); hi = max(v)
    early = [u[0] for u in v if u[1] < 64]; late = [u[0] for u in v if u[1] >= 192]
    print(k, f"dx={b[0]-a[0]:6} dy={b[1]-a[1]:5} u {lo[0]:+.3f}@{lo[1]:3} .. {hi[0]:+.3f}@{hi[1]:3}  early {min(early):+.2f}..{max(early):+.2f} late {min(late):+.2f}..{max(late):+.2f}")
def envelope(title, key, n=8):
    bins = collections.defaultdict(list)
    for (frame, band, y, px, d, p, e, inner, outer, a, b), u in zip(rows, us): bins[key(y, d, a, b)].append(u[0])
    print(title)
    for k in sorted(bins): print(f"   {k!s:>8} n={len(bins[k]):5} u {min(bins[k]):+.3f} .. {max(bins[k]):+.3f}")
envelope("by distance, eighths of a pixel", lambda y, d, a, b: int(d * 8))
envelope("by row, 32s", lambda y, d, a, b: y // 32)
envelope("by |dx| in 100s of sixteenths", lambda y, d, a, b: abs(b[0] - a[0]) // 100)
envelope("by sign of dx", lambda y, d, a, b: (b[0] > a[0]))
