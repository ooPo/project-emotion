"""The one minor edge of the `minorthird` set: for each band, over slopes in eighths of 1/2^17
of a pixel a row and each way of pairing rows, the most rows a start can meet; the best few.
usage: third.py <name> <frame> <band>"""
import sys, pickle, collections
name, key = sys.argv[1], (int(sys.argv[2]), int(sys.argv[3])); left = "left" in name
v = [r for r in pickle.load(open(f"build/aa1/{name}-rows.pkl", "rb")) if (r[0], r[1]) == key]
def in64(s8): return -((-s8) // 512) * 512 if left else (s8 // 512) * 512
def out64(s8): return (s8 // 512) * 512 if left else -((-s8) // 512) * 512
WAYS = {"single": lambda y, s: y * s, "even ref, inward": lambda y, s: (y >> 1) * 2 * s + (y & 1) * in64(s), "even ref, outward": lambda y, s: (y >> 1) * 2 * s + (y & 1) * out64(s),
        "odd ref, inward": lambda y, s: ((y >> 1) * 2 + 1) * s - (1 - (y & 1)) * (-in64(-s)), "odd ref, outward": lambda y, s: ((y >> 1) * 2 + 1) * s - (1 - (y & 1)) * (-out64(-s))}
res = []
for nm, f in WAYS.items():
    for s in range(-3876 * 8, -3864 * 8 + 1):
        ev = []
        for frame, band, y, px, d, p, e, inner, outer, a, b in v:
            base = f(y, s)
            if left: A = 2048 * (px + 1) - 16 * p; l, h = (A - 16) * 512 + 1 - base, A * 512 - base
            else: A = 16 * p + 2048 * (px - 1); l, h = A * 512 - base, (A + 16) * 512 - 1 - base
            ev.append((l, 0)); ev.append((h, 1))
        ev.sort(); c = top = 0; at = 0
        for value, k in ev:
            if k == 0:
                c += 1
                if c > top: top, at = c, value
            else: c -= 1
        res.append((top, nm, s / 8, at / 8))
a, b = v[0][9], v[0][10]
print(len(v), "rows; true line at row 0:", (a[0] * 8192 - a[1] * (-122 / 4131 * 131072) / 16))
for r in sorted(res, reverse=True)[:8]: print("  ", r)
