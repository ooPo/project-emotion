"""Along each shallow tallest edge: how far under the exact coverage the console's is, in
1/2^17 of a pixel, bracketed in each sixth of the frame's width (console = floor(exact -
delta): delta lies between the greatest of exact - p - 1 and the least of exact - p there).
usage: tall2.py <name>"""
import pickle, sys, collections
from fractions import Fraction as F
name = sys.argv[1]; top = "top" in name
rows = pickle.load(open(f"build/aa1/{name}-tall.pkl", "rb"))
by = collections.OrderedDict()
for r in rows: by.setdefault((r[0], r[1]), []).append(r)
for key, v in by.items():
    a, b, t = v[0][6], v[0][7], v[0][8]; S = F(b[1] - a[1], b[0] - a[0]); out = []
    for i in range(6):
        lo, hi = -10**9, 10**9
        for frame, band, x, py, p, em, a_, b_, t_ in v:
            if not i * 86 <= x < (i + 1) * 86 or p in (0, 127, 128): continue
            ye = F(a[1], 16) + S * (x - F(a[0], 16))
            exact = ((py + 1 - ye) if top else (ye - (py - 1))) * 1024 * 128        # in units of 1/2^17 px
            lo = max(lo, exact - (p + 1) * 1024); hi = min(hi, exact - p * 1024)
        out.append(f"[{float(lo):6.0f},{float(hi):6.0f}]" if lo > -10**9 else "       -       ")
    print(f"f{key[0]} b{key[1]} slope {float(S * 131072):9.2f} third {'left' if t[0] < 0 else 'right'}:", " ".join(out))
