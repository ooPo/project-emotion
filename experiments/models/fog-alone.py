"""Fog and colour on their own, asked of a PS2: random triangles whose colour is white at every
corner and whose fog varies, fogged toward black, so that a pixel is its fog less one; and
triangles whose fog is 255 at every corner and whose colour varies, fogged toward white, so that
a pixel is its colour. Each scored against colour's block rule (scripts/gs-interpolation)."""
import sys, random, collections
sys.path.insert(0, "experiments/models")
from gs_ask import *
def make(seed, frames_wanted, vary):
    rng = random.Random(seed); frames = []
    for _ in range(frames_wanted):
        frame = []
        for cy in range(0, 256, 32):
            for cx in range(0, 512, 32):
                while True:
                    pts = [(cx * 16 + rng.randrange(8, 504), cy * 16 + rng.randrange(8, 504)) for _ in range(3)]
                    if abs((pts[1][0] - pts[0][0]) * (pts[2][1] - pts[0][1]) - (pts[2][0] - pts[0][0]) * (pts[1][1] - pts[0][1])) > 16 * 16 * 100: break
                if vary == "fog": vals = [(255, 255, 255, rng.randrange(256)) for _ in pts]
                else: vals = [(rng.randrange(256), rng.randrange(256), rng.randrange(256), 255) for _ in pts]
                frame.append(([(x, y, v) for (x, y), v in zip(pts, vals)], (cx, cy, cx + 31, cy + 31)))
        frames.append(frame)
    return frames
def study(vary, frames_wanted=6):
    frames = make("fog alone " + vary, frames_wanted, vary)
    pixels = ask(frames, fog=0x000000 if vary == "fog" else 0xFFFFFF)
    off = collections.Counter(); shapes = collections.defaultdict(lambda: [0, 0])
    for frame, px in zip(frames, pixels):
        for v, sc in frame:
            v = list(v)
            for ch in ((3,) if vary == "fog" else (0, 1, 2)):
                rule = gi.block_model(v, None, ch); lo = min(p[2][ch] for p in v); hi = max(p[2][ch] for p in v)
                for y, xs in gi.covered(v, sc).items():
                    for x in xs:
                        want = max(lo, min(hi, rule(x, y)))
                        got = (px[y * 512 + x] >> (0 if vary == "fog" else 8 * ch)) & 255
                        if vary == "fog": want = max(0, want - 1) if want else 0
                        off[got - want] += 1
    total = sum(off.values())
    print("%s alone: %d values, %d as the rule has them (%.2f%%); off by: %s" % (vary, total, off[0], 100 * off[0] / total, dict(sorted((k, v) for k, v in off.items() if k))))
if __name__ == "__main__":
    study("fog"); study("colour")
