"""How depth's step combines the two edges' Z differences: triangles with a vertical left edge
128 sixteenths tall and a top edge that slants down by `a`, corners at Z of z0, z0 + dz1 (top
right) and z0 + dz2 (bottom left), so the gradient across is (dz1 * 128 - dz2 * a) / (w * 128).
For each, the (least, most) the chain's step falls short of the exact one cut to 10 bits."""
import sys, random, collections
sys.path.insert(0, "experiments/models")
from depth_steps import *
def triangle2(cell, t):
    (cx, cy), (w, a, z0, dz1, dz2) = cell, t
    x0, y0 = cx * 16 + 8, cy * 16 - 48
    return [(x0, y0, z0), (x0 + w, y0 + a, z0 + dz1), (x0, y0 + 128, z0 + dz2)], (cx, cy, cx + 255, cy + 3)
def rule2(v, short_x, short_y):
    gx, gy = gd.gradients([(x, y, (z,)) for x, y, z in v], None)
    sx = 1 if gx > 0 else -1; sy = 1 if gy > 0 else -1
    chain = gd.cut(gx, 10, "zero") - sx * Fraction(short_x, 1024); chain_y = gd.cut(gy, 10, "zero") - sy * Fraction(short_y, 1024)
    fine = gd.cut(chain, 6, "zero")
    on = {3: gd.cut(fine, 4, "down"), 1: -gd.cut(fine, 4, "up"), 0: -gd.cut(2 * fine, 4, "up"), 2: 0}
    left = v[0]; start = (-(-left[0] // 16)) // 2 * 2
    def value(x, y):
        position = (x - start) % 4
        return floor(left[2] + chain * (x - position + 2 - Fraction(left[0], 16)) + chain_y * (y - Fraction(left[1], 16)) + on[position])
    return value
def shortfalls2(ts, xs_tries=range(-6, 9), ys_tries=range(-3, 6)):
    cells = [c for c in CELLS if c[1] >= 4]
    frames = [[triangle2(c, t) for c, t in zip(cells, ts[at:at + len(cells)])] for at in range(0, len(ts), len(cells))]
    pixels = ask(frames, depth=True); out = []
    for frame, px in zip(frames, pixels):
        for v, sc in frame:
            y = sc[1]; lo = min(p[2] for p in v); hi = max(p[2] for p in v)
            xs = gi.covered([(a, b, None) for a, b, c in v], sc).get(y, [])
            fits = sorted({kx for kx in xs_tries for ky in ys_tries if all(max(lo, min(hi, rule2(v, kx, ky)(x, y))) == px[y * 512 + x] for x in xs)})
            out.append((fits[0], fits[-1]) if fits and len(xs) > 40 else None)
    return out
if __name__ == "__main__":
    rng = random.Random("two edges"); w = 4000; Z = 1 << 31
    kinds = {
        "dz1 alone, under 2^16": [(w, 32, Z, rng.randrange(1 << 12, 1 << 16), 0) for _ in range(48)],
        "dz2 alone, under 2^16, negative": [(w, 32, Z, 0, -rng.randrange(1 << 12, 1 << 16)) for _ in range(48)],
        "dz2 alone, under 2^16, positive": [(w, 32, Z, 0, rng.randrange(1 << 12, 1 << 16)) for _ in range(48)],
        "dz1 negative alone, under 2^16": [(w, 32, Z, -rng.randrange(1 << 12, 1 << 16), 0) for _ in range(48)],
        "both under 2^16, dz1 + dz2 -": [(w, 32, Z, rng.randrange(1 << 12, 1 << 16), -rng.randrange(1 << 12, 1 << 16)) for _ in range(64)],
        "both under 2^16, both +": [(w, 32, Z, rng.randrange(1 << 14, 1 << 16), rng.randrange(1 << 12, 1 << 16)) for _ in range(64)],
        "dz1 multiple of 2^16 + dz2 under": [(w, 32, Z, rng.randrange(1, 1 << 10) << 16, -rng.randrange(1 << 12, 1 << 16)) for _ in range(64)],
    }
    import pickle
    out = {}
    for kind, ts in kinds.items():
        res = shortfalls2(ts); out[kind] = list(zip(ts, res))
        print(kind, collections.Counter(None if s is None else s if s[0] != s[1] else s[0] for s in res).most_common(6), flush=True)
    pickle.dump(out, open("build/gs-ask/depth-two-edges.pkl", "wb"))
