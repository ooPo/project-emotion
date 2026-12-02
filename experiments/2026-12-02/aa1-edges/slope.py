"""Measures the slope the console used on each edge: the slopes s (in 1/2^21 of a pixel a row)
for which some starting x gives every row's coverage as (4096 (px + 1) - floor(4096 x) - 2k)
>> 5, x = X0 + row * s. Prints the range of s in 1/2^17 beside the exact slope there."""
import pickle, sys, collections, math
from fractions import Fraction as F
name = sys.argv[1]
rows = pickle.load(open(f"build/aa1/{name}-rows.pkl", "rb"))
edges = collections.OrderedDict()
for r in rows: edges.setdefault((r[0], r[1]), []).append(r)
for (frame, band), v in edges.items():
    a, b = v[0][9], v[0][10]
    g = ((min(a[0], b[0]) // 16) + 1) & ~1
    S = F(b[0] - a[0], b[1] - a[1])
    centre = round(S * 2**21)
    good = []
    for s21 in range(centre - 24, centre + 25):
        s = F(s21, 2**21)
        lo, hi = F(-10**9), F(10**9)
        for frame_, band_, y, px, d, p, e, inner, outer, a_, b_ in v:
            k2 = 2 * ((px - g) % 4)
            # 32 p <= 4096 (px+1) - floor(4096 x) - k2 < 32 (p+1)   =>   floor(4096 x) in (A - 32, A], A = 4096 (px+1) - k2 - 32 p
            A = 4096 * (px + 1) - k2 - 32 * p
            # floor(4096 x) <= A  <=>  4096 x < A + 1 ;  floor(4096 x) > A - 32  <=>  4096 x >= A - 31
            hi = min(hi, F(A + 1, 4096) - y * s)     # X0 < hi
            lo = max(lo, F(A - 31, 4096) - y * s)    # X0 >= lo
        if lo < hi: good.append((s21, lo, hi))
    exact0 = (F(a[0]) + (0 - a[1]) * S) / 16
    if good:
        mid = good[len(good) // 2]
        print(f"f{frame} b{band} dx={b[0]-a[0]:+5} dy={b[1]-a[1]} exact S*2^17={float(S*2**17):9.3f} console's in [{good[0][0]/16:9.3f}, {good[-1][0]/16:9.3f}]  exact x at row 0 less X0, /4096: [{float((exact0-mid[2])*4096):+.2f}, {float((exact0-mid[1])*4096):+.2f}] at the middle slope")
    else:
        print(f"f{frame} b{band} dx={b[0]-a[0]:+5} dy={b[1]-a[1]} exact S*2^17={float(S*2**17):9.3f} no slope near it meets every row")
