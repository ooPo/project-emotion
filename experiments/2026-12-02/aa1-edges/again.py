"""Replays build/aa1/ask-<name>.cmd.gz in the emulator as it now is and compares it with what
the console answered, for a set of whole triangles (ask.py's `triangles`): each differing pixel
is laid to the edge it's nearest outside of, and counted by that edge's kind.

usage: again.py <name> [list]"""
import importlib.machinery, importlib.util, pickle, struct, sys, gzip, collections
from fractions import Fraction as F
l = importlib.machinery.SourceFileLoader("gp", "scripts/gs-probe"); s = importlib.util.spec_from_loader("gp", l)
gp = importlib.util.module_from_spec(s); l.exec_module(gp)
name = sys.argv[1]
kind, side, edges, P, _ = pickle.load(open(f"build/aa1/{name}.pkl", "rb"))
blob = gzip.open(f"build/aa1/ask-{name}.cmd.gz").read()
gp.WORK.mkdir(parents=True, exist_ok=True)
emu = gp.run_in_emulator(blob, "aa1again")
W, H = gp.WIDTH, gp.HEIGHT; n = W * H; frames = len(P)
E = [struct.unpack(f"<{n}I", emu[i * n * 4:(i + 1) * n * 4]) for i in range(frames)]
total = collections.Counter(); wrong = collections.Counter(); shown = 0; by = collections.Counter()
for frame, cell, a, b, c in edges:
    x0, y0 = cell % 8 * 64, cell // 8 * 64
    area = (b[0] - a[0]) * (c[1] - a[1]) - (c[0] - a[0]) * (b[1] - a[1])
    if area == 0: continue
    o = 1 if area > 0 else -1
    tall = max((abs(q[1] - p[1]), i) for i, (p, q) in enumerate(((a, b), (b, c), (c, a))))[1]
    for y in range(y0, y0 + 64):
        for x in range(x0, x0 + 64):
            p = P[frame][y * W + x] >> 24; e = E[frame][y * W + x] >> 24
            if p in (0, 128) and e == p: continue
            best = None
            for i, (u, v) in enumerate(((a, b), (b, c), (c, a))):
                ex, ey = v[0] - u[0], v[1] - u[1]; major = max(abs(ex), abs(ey))
                if major == 0: continue
                inside = (ex * (y * 16 - u[1]) - ey * (x * 16 - u[0])) * o
                steep = abs(ey) >= abs(ex)
                along = y * 16 if steep else x * 16
                lo, hi = (min(u[1], v[1]), max(u[1], v[1])) if steep else (min(u[0], v[0]), max(u[0], v[0]))
                if -16 * major <= inside <= 0 and lo - 16 <= along <= hi + 16:
                    end = min(along - lo, hi - along)
                    inward = ((-ey if steep else ex) * o) > 0
                    key = ("steep" if steep else "shallow", ("left" if inward else "right") if steep else ("top" if inward else "bottom"),
                           "tallest" if i == tall else "other", "end" if end < 32 else "middle")
                    if best is None or end > best[0]: best = (end, key, major)
            key = best[1] if best else ("no edge",)
            total[key] += 1
            if p != e:
                wrong[key] += 1; by[e - p] += 1
                if len(sys.argv) > 2 and shown < 60:
                    shown += 1; print(f"f{frame} c{cell} ({x},{y}) console {p} emulator {e} {key} {a} {b} {c}")
print("differing:", sum(wrong.values()), "of", sum(total.values()), "fringe pixels; emulator less console:", sorted(by.items())[:20])
for key in sorted(total): print(f"   {' '.join(key):34} {wrong[key]:5} of {total[key]:5}")
