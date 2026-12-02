"""Along each steep edge of build/aa1/<name>.pkl: the console's coverage of the fringe pixel
against the exact distance from its centre to the edge, row by row."""
import pickle, sys, collections
from fractions import Fraction as F
kind, side, edges, P, E = pickle.load(open(f"build/aa1/{sys.argv[1]}.pkl", "rb"))
W = 512
res = collections.Counter(); resE = collections.Counter(); rows = []
for frame, band, a, b, third in edges:
    (ax, ay), (bx, by) = a, b
    for y in range(4, 252):
        cy = y * 16                                      # the centre, in sixteenths
        if not ay + 256 <= cy <= by - 256: continue      # a short edge: keep clear of its ends
        xe = F(ax) + F(bx - ax) * (cy - ay) / (by - ay)  # the edge there, in sixteenths
        # pixel centres are at whole coordinates; the nearest centre outside
        if side == "left":
            px = (xe - F(1, 10**9)) // 16                # centre strictly left of the edge
            d = (xe - px * 16) / 16
        else:
            px = -((-xe) // 16)                           # centre at or right of the edge
            d = (px * 16 - xe) / 16
        px = int(px)
        p = P[frame][y * W + px] >> 24; e = E[frame][y * W + px] >> 24
        inner = P[frame][y * W + px + (1 if side == "left" else -1)] >> 24
        outer = P[frame][y * W + px - (1 if side == "left" else -1)] >> 24
        rows.append((frame, band, y, px, d, p, e, inner, outer, a, b))
        res[p - (128 - int(128 * d))] += 1; resE[e - p] += 1
print("console minus (128 - floor(128 d)):", sorted(res.items()))
print("emulator minus console:", sorted(resE.items()))
print("inner neighbours:", collections.Counter(r[7] for r in rows).most_common(4), "outer:", collections.Counter(r[8] for r in rows).most_common(4))
pickle.dump(rows, open(f"build/aa1/{sys.argv[1]}-rows.pkl", "wb"))
# where along the edge do misses fall, and at what distances
bad = [r for r in rows if r[5] != 128 - int(128 * r[4])]
print("misses:", len(bad), "of", len(rows))
for r in bad[:25]:
    frame, band, y, px, d, p, e, inner, outer, a, b = r
    print(f"f{frame} b{band} y={y:3} d*128={float(d*128):8.3f} ps2={p:3} emu={e:3} inner={inner} outer={outer} slope={(b[0]-a[0])/(b[1]-a[1]):+.4f}")
