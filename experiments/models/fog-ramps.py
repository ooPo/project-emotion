"""Colour ramps with fog off and on (fog 255 at every corner, toward white, which leaves a whole
colour as it is), asked of a PS2: right triangles 120 pixels wide whose colour changes only from
left to right, at many gradients and starting places. Prints rows of both and their difference."""
import sys, random, collections
sys.path.insert(0, "experiments/models")
from gs_ask import *
def make(seed="fog ramps"):
    rng = random.Random(seed); frame = []
    for cy in range(0, 256, 8):
        for cx in range(0, 512, 128):
            x0 = cx * 16 + rng.randrange(16, 64); y0 = cy * 16 + rng.randrange(0, 16); w = 1920
            a, b = [tuple(rng.randrange(256) for _ in range(3)) for _ in range(2)]
            frame.append(([(x0, y0, a + (255,)), (x0 + w, y0, b + (255,)), (x0, y0 + 112, a + (255,))], (cx, cy, cx + 127, cy + 7)))
    return [frame]
if __name__ == "__main__":
    frames = make()
    plain = [[([(x, y, v[:3]) for x, y, v in verts], sc) for verts, sc in f] for f in frames]
    off = ask(plain)[0]; on = ask(frames, fog=0xFFFFFF)[0]
    by_position = collections.Counter(); total = collections.Counter()
    for n, (v, sc) in enumerate(frames[0]):
        v = list(v); rows = gi.covered(v, sc); y = min(rows) + 1; xs = rows[y]
        start = (v[0][0] // 16 + 1) // 2 * 2
        for ch in range(3):
            d = [((on[y * 512 + x] >> 8 * ch) & 255) - ((off[y * 512 + x] >> 8 * ch) & 255) for x in xs]
            for x, e in zip(xs, d): by_position[((x - start) % 8, e)] += 1; total[(x - start) % 8] += 1
            if n < 6 and ch == 0:
                print("gradient %+.4f a pixel, from x %.4f" % ((v[1][2][0] - v[0][2][0]) / 120, v[0][0] / 16 % 128))
                print("   off: " + " ".join("%3d" % ((off[y * 512 + x] >> 8 * ch) & 255) for x in xs[:40]))
                print("   on:  " + " ".join("%3d" % ((on[y * 512 + x] >> 8 * ch) & 255) for x in xs[:40]))
                print("   diff by place in the block of 8: " + "".join("." if e == 0 else "+" if e > 0 else "-" for e in d) )
    print("share of pixels that differ, by place in the block of 8 (+1, -1):")
    for p in range(8): print("  %d: +%.3f -%.3f" % (p, by_position[(p, 1)] / total[p], by_position[(p, -1)] / total[p]))
