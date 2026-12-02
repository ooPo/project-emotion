"""A line an edge of build/aa1/<name>-rows.pkl: the fringe column's place in its group, the
lengths of the runs of rows that share a coverage, and the bounds on the error (coverage =
floor(exact + e)) that the first and last changes of coverage give."""
import pickle, sys, collections
rows = pickle.load(open(f"build/aa1/{sys.argv[1]}-rows.pkl", "rb"))
edges = collections.OrderedDict()
for r in rows: edges.setdefault((r[0], r[1]), []).append(r)
for (frame, band), v in edges.items():
    a, b = v[0][9], v[0][10]
    g = ((min(a[0], b[0]) // 16) + 1) & ~1
    steps = []   # (row, px, e lower, e upper) at each change of coverage within a column
    lengths = []; start = v[0][2]
    for prev, cur in zip(v, v[1:]):
        if (prev[3], prev[5]) != (cur[3], cur[5]):
            lengths.append(cur[2] - start); start = cur[2]
            if prev[3] == cur[3]:
                ep, ec = float(128 - 128 * prev[4]), float(128 - 128 * cur[4])
                lo = max(prev[5] - ep, cur[5] - ec); hi = min(prev[5] + 1 - ep, cur[5] + 1 - ec)
                steps.append((cur[2], lo, hi))
    ks = sorted({(r[3] - g) % 4 for r in v})
    first = f"e [{steps[0][1]:+.3f},{steps[0][2]:+.3f})@{steps[0][0]}" if steps else f"cov {v[0][5]} exact {float(128-128*v[0][4]):.3f}"
    last = f"[{steps[-1][1]:+.3f},{steps[-1][2]:+.3f})@{steps[-1][0]}" if steps else ""
    print(f"f{frame} b{band} x={a[0]//16}+{a[0]%16:2}/16 dx={b[0]-a[0]:+d} dy={b[1]-a[1]} k={ks} {first} .. {last} runs {lengths[1:14]}")
