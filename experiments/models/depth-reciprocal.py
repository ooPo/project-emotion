"""Whether the reciprocal of a triangle's area falls short, for thousands of areas: small
triangles anywhere in a cell, their corners on any sixteenth, with Z of 16 a pixel across exactly
(16 times x, so whole at every corner). A gradient that falls short gives one less than the
exact value over most of the triangle; one that doesn't gives it. Kept in
build/gs-ask/depth-reciprocal.pkl as (doubled area in square sixteenths, share of pixels below
the exact value, pixels)."""
import sys, random, pickle, collections
sys.path.insert(0, "experiments/models")
from gs_ask import *
def make(seed, frames_wanted, cell=(32, 16), slope=16):
    rng = random.Random(seed); frames = []
    cw, chh = cell
    for _ in range(frames_wanted):
        frame = []
        for cy in range(0, 256, chh):
            for cx in range(0, 512, cw):
                while True:
                    pts = [(cx * 16 + rng.randrange(8, cw * 16 - 8), cy * 16 + rng.randrange(4, chh * 16 - 4)) for _ in range(3)]
                    d = abs((pts[1][0] - pts[0][0]) * (pts[2][1] - pts[0][1]) - (pts[2][0] - pts[0][0]) * (pts[1][1] - pts[0][1]))
                    if d > 16 * 16 * 40: break
                frame.append(([(x, y, (x - cx * 16) * slope // 16 * 1 if slope % 16 == 0 else (x - cx * 16) * slope // 16) for x, y in pts], (cx, cy, cx + cw - 1, cy + chh - 1)))
        frames.append(frame)
    return frames
def measure(frames, pixels):
    out = []
    for frame, px in zip(frames, pixels):
        for v, sc in frame:
            v = list(v)
            d = abs(gi.doubled_area([(x, y, None) for x, y, z in v]))
            rows = gi.covered([(x, y, None) for x, y, z in v], sc)
            x0, z0 = v[0][0], v[0][2]
            below = same = other = 0
            for y, xs in rows.items():
                for x in xs:
                    exact = z0 + (x * 16 - x0)          # 16 a pixel: one a sixteenth
                    got = px[y * 512 + x]
                    if got == exact: same += 1
                    elif got == exact - 1: below += 1
                    else: other += 1
            n = below + same + other
            if n >= 12: out.append((d, below / n, n, other))
    return out
if __name__ == "__main__":
    frames = make("depth reciprocal", 24)
    px = ask(frames, depth=True)
    res = measure(frames, px)
    pickle.dump(res, open("build/gs-ask/depth-reciprocal.pkl", "wb"))
    hist = collections.Counter(round(b * 10) / 10 for d, b, n, o in res)
    print(len(res), "triangles; share of pixels below exact:", sorted(hist.items()), "with other values:", sum(1 for r in res if r[3]))
