"""The upright and nearly upright edges of build/aa1/<name>-rows.pkl: each edge's coverage as
runs of rows, beside the exact value where each run starts."""
import pickle, sys, collections
rows = pickle.load(open(f"build/aa1/{sys.argv[1]}-rows.pkl", "rb"))
edges = collections.OrderedDict()
for r in rows: edges.setdefault((r[0], r[1]), []).append(r)
for (frame, band), v in edges.items():
    a, b = v[0][9], v[0][10]
    g = ((min(a[0], b[0]) // 16) + 1) & ~1
    runs = []
    for frame_, band_, y, px, d, p, e, inner, outer, a_, b_ in v:
        exact = float(128 - 128 * d)
        if runs and runs[-1][1] == p and runs[-1][0] == px: runs[-1][3] = y; runs[-1][5] = exact
        else: runs.append([px, p, y, y, exact, exact])
    print(f"f{frame} b{band} a={a} dx={b[0]-a[0]:+d} dy={b[1]-a[1]} x frac={a[0]%16:2} group origin {g}")
    for px, p, y0, y1, e0, e1 in runs:
        print(f"      px={px} k={(px-g)%4} cov={p:3} rows {y0:3}-{y1:3} exact {e0:8.3f} .. {e1:8.3f}")
