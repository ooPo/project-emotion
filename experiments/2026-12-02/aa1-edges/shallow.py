"""The shallow edges of build/aa1/<name>.pkl turned into the steep edges' rows, x and y changed
round, so the steep edges' scripts read them: a column is a "row", and the fringe pixel is the
one above a top edge ("left") or below a bottom edge ("right")."""
import pickle, sys, collections
from fractions import Fraction as F
kind, side, edges, P, E = pickle.load(open(f"build/aa1/{sys.argv[1]}.pkl", "rb"))
W = 512; rows = []; res = collections.Counter(); inner_c = collections.Counter(); outer_c = collections.Counter()
for frame, band, a, b, third in edges:
    (ax, ay), (bx, by) = a, b
    for x in range(4, 508):
        ye = F(ay) + F(by - ay) * (x * 16 - ax) / (bx - ax)
        if side == "left":
            py = (ye - F(1, 10**9)) // 16; d = (ye - py * 16) / 16
        else:
            py = -((-ye) // 16); d = (py * 16 - ye) / 16
        py = int(py); step = 1 if side == "left" else -1
        p = P[frame][py * W + x] >> 24; e = E[frame][py * W + x] >> 24
        inner = P[frame][(py + step) * W + x] >> 24; outer = P[frame][(py - step) * W + x] >> 24
        rows.append((frame, band, x, py, d, p, e, inner, outer, (ay, ax), (by, bx)))
        res[p - (128 - int(128 * d))] += 1; inner_c[inner] += 1; outer_c[outer] += 1
print("console minus (128 - floor(128 d)):", sorted(res.items())[:12])
print("emulator matches", sum(r[5] == r[6] for r in rows), "of", len(rows), " inner:", inner_c.most_common(3), "outer:", outer_c.most_common(3))
pickle.dump(rows, open(f"build/aa1/{sys.argv[1]}-rows.pkl", "wb"))
