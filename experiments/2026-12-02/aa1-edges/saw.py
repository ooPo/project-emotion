"""Fits each edge's per-column error with a sawtooth 4 columns long: e = c + s * ((px - phase)
mod 4), and prints the phase, the step and how many columns' bounds it meets, with the edge."""
import pickle, sys, collections
name = sys.argv[1]
runs = pickle.load(open(f"build/aa1/{name}-runs.pkl", "rb")); rows = pickle.load(open(f"build/aa1/{name}-rows.pkl", "rb"))
edge = {(r[0], r[1]): (r[9], r[10]) for r in rows}
by = collections.defaultdict(list)
for (f, b, px), (lo, hi, n, y0, y1) in runs.items():
    if n >= 3: by[(f, b)].append((px, lo, hi))
tally = collections.Counter()
for k in sorted(by):
    a, b = edge[k]; cols = by[k]
    if len(cols) < 8: continue
    best = None
    for phase in range(4):
        for si in range(-60, 61):
            s = si / 400
            # the range of c that each column allows, and the c that meets most
            events = []
            for px, lo, hi in cols:
                t = (px - phase) % 4
                events.append((lo - s * t, 1)); events.append((hi - s * t, -1))
            events.sort(); count = top = 0; at = 0
            for v, d in events:
                count += d
                if count > top: top, at = count, v
            if best is None or top > best[0]: best = (top, phase, s, at)
    top, phase, s, c = best
    tally[(phase, b[0] > a[0])] += 1
    print(f"{k} a={a} b={b} cols={len(cols):2} met={top:2} phase={phase} step={s:+.3f} c={c:+.3f}  a.x%4={a[0]/16%4:.2f} rows/col={abs((b[1]-a[1])/(b[0]-a[0])):.1f}")
print(sorted(tally.items()))
