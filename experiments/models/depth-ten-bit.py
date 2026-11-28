"""Every area whose odd part has exactly ten significant bits, asked of a PS2 one by one: for
each odd m from 513 to 1023, three triangles m sixteenths wide with doubled area m * 128 (flat
topped), m * 128 (sheared, from another sixteenth) and m * 64, with Z of 16 a pixel across.
Prints which keep the full gradient, beside what the reciprocal loses at its 32nd bit. Kept in
build/gs-ask/depth-ten-bit.pkl as {m: [share of pixels below exact, for each shape]}."""
import sys, pickle
sys.path.insert(0, "experiments/models")
from gs_ask import *
import importlib
dr = importlib.import_module("depth-reciprocal")
def shapes(m, cx, cy):
    x0, y0 = cx * 16 + 40, cy * 16 + 24
    z = lambda x: x - cx * 16
    a = [(x0, y0), (x0 + m, y0), (x0, y0 + 128)]
    b = [(x0 + 5, y0 + 3), (x0 + 5 + m, y0 + 3), (x0 + 165, y0 + 131)]
    c = [(x0, y0), (x0 + m, y0), (x0 + 37, y0 + 64)]
    return [[(x, y, z(x)) for x, y in s] for s in (a, b, c)]
if __name__ == "__main__":
    ms = list(range(513, 1024, 2)); jobs = [(m, k) for m in ms for k in range(3)]
    frames = []; cells = [(cx, cy) for cy in range(0, 256, 16) for cx in range(0, 512, 128)]
    for at in range(0, len(jobs), len(cells)):
        frames.append([(shapes(m, cx, cy)[k], (cx, cy, cx + 127, cy + 15)) for (m, k), (cx, cy) in zip(jobs[at:at + len(cells)], cells)])
    px = ask(frames, depth=True)
    res = {}
    for frame, p, at in zip(frames, px, range(0, len(jobs), len(cells))):
        for (m, k), (d, share, n, other) in zip(jobs[at:], dr.measure([[t] for t in frame], [p] * len(frame))):
            res.setdefault(m, []).append((share, other, d))
    pickle.dump(res, open("build/gs-ask/depth-ten-bit.pkl", "wb"))
    for m in ms:
        lost = (1 << 41) % m / m          # the fraction past the 32nd bit of 1/m
        print(m, format(m, "010b"), " ".join("%.2f%s" % (s, "!" if o else " ") for s, o, d in res[m]), "lost %.3f" % ((1 << 41) / m % 1))
