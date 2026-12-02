"""Asks a PS2 for AA1's coverage along one long edge at a time: flat AA1 triangles without ABE
over a cleared frame, where the alpha written is each pixel's coverage. Eight bands of 64
columns to a frame, each with a triangle whose one steep edge runs the frame's height (or,
turned, four bands of 64 rows with a shallow edge the frame's width); the other two edges meet
far outside the band's scissor. Kept in build/aa1/<name>.pkl as (edges, ps2 frames, emulator
frames), an edge (band, (ax, ay), (bx, by), (cx, cy)) in sixteenths.

usage: ask.py <name> <steep|upright|exact|heights|shallow|triangles> <left|right> <seed> [frames]"""
import importlib.machinery, importlib.util, pickle, random, struct, sys, pathlib
l = importlib.machinery.SourceFileLoader("gp", "scripts/gs-probe"); s = importlib.util.spec_from_loader("gp", l)
gp = importlib.util.module_from_spec(s); l.exec_module(gp)
name, kind, side, seed = sys.argv[1], sys.argv[2], sys.argv[3], int(sys.argv[4])
frames = int(sys.argv[5]) if len(sys.argv) > 5 else 6
r = random.Random(seed)
W, H = gp.WIDTH, gp.HEIGHT
c = gp.Commands(); gp.setup(c)
edges = []
OFFSET = 1024 * 16
for frame in range(frames):
    gp.clear(c)
    for band in range(32 if kind == "triangles" else 4 if kind == "shallow" else 8):
        if kind == "triangles":
            # Whole triangles, one to a cell of 64 by 64: every edge, end and corner at once.
            x0, y0 = band % 8 * 64, band // 8 * 64
            gp.scissor(c, x0, y0, x0 + 63, y0 + 63)
            point = lambda: ((x0 + 4) * 16 + r.randrange(56 * 16), (y0 + 4) * 16 + r.randrange(56 * 16))
            a, b, third = point(), point(), point()
        elif kind == "upright":
            # Upright and all but upright: x moves 0, 1 or 2 sixteenths over the frame's height,
            # so each step of coverage shows where the error crosses a sixteenth of a step.
            x0 = band * 64
            gp.scissor(c, x0, 0, x0 + 63, H - 1)
            dx = [0, 0, 1, -1, 2, -2, 3, -3][band]
            xa = (x0 + 20 + r.randrange(8)) * 16 + r.randrange(16)
            a = (xa, r.randrange(-64, 16))
            b = (xa + dx, H * 16 + r.randrange(-16, 64))
            far = (x0 + 400) * 16 if side == "left" else (x0 - 400) * 16
            third = (far, r.randrange(100 * 16, 156 * 16))
        elif kind == "exact":
            # Slopes the console holds exactly: 4,096 sixteenths of rows down and a whole number
            # of sixteenths across, so that only where the stepping starts is left to find.
            x0 = band * 64
            gp.scissor(c, x0, 0, x0 + 63, H - 1)
            dx = r.choice([-1, 1]) * r.randrange(20, 400)
            xa = (x0 + 32) * 16 + r.randrange(-64, 64) - dx // 2
            a = (xa, r.randrange(-64, 16))
            b = (xa + dx, a[1] + 4096)
            far = (x0 + 400) * 16 if side == "left" else (x0 - 400) * 16
            third = (far, r.randrange(100 * 16, 156 * 16))
        elif kind == "heights":
            # Edges of other heights, a band each: powers of two, and others with slopes the
            # console holds exactly (dx a multiple of the height's odd part) or doesn't.
            x0 = band * 64
            gp.scissor(c, x0, 0, x0 + 63, H - 1)
            dy, step = [(2048, 1), (8192, 1), (16384, 1), (6144, 3), (6144, 1), (3072, 3), (5120, 5), (12288, 3)][band]
            dx = r.choice([-1, 1]) * r.randrange(20, 400) * dy // 4096 // step * step
            ay = r.randrange(4096 - dy - 64, 16) if dy >= 4096 else r.randrange(-64, 4096 - dy + 64)
            top, bottom = max(ay, 0), min(ay + dy, 4096)
            middle = (top + bottom) // 2 - ay                       # the seen part's middle row
            xa = (x0 + 32) * 16 + r.randrange(-64, 64) - dx * middle // dy
            a = (xa, ay)
            b = (xa + dx, ay + dy)
            far = (x0 + 400) * 16 if side == "left" else (x0 - 400) * 16
            third = (far, ay + dy // 2 + r.randrange(-64, 64))
        elif kind == "minor":
            # A steep edge the frame's height that isn't its triangle's tallest: the third vertex
            # is far to the side and far below (even bands) or above (odd bands).
            x0 = band * 64
            gp.scissor(c, x0, 0, x0 + 63, H - 1)
            lo, hi = (x0 + 8) * 16, (x0 + 56) * 16
            a = (r.randrange(lo, hi), r.randrange(-64, 16))
            b = (r.randrange(lo, hi), H * 16 + r.randrange(-16, 64))
            far = (x0 + 400) * 16 if side == "left" else (x0 - 400) * 16
            third = (far + r.randrange(-64, 64), (b[1] + r.randrange(280 * 16, 320 * 16)) if band % 2 == 0 else (a[1] - r.randrange(280 * 16, 320 * 16)))
        elif kind == "steep":
            x0 = band * 64
            gp.scissor(c, x0, 0, x0 + 63, H - 1)
            lo, hi = (x0 + 8) * 16, (x0 + 56) * 16
            a = (r.randrange(lo, hi), r.randrange(-64, 16))
            b = (r.randrange(lo, hi), H * 16 + r.randrange(-16, 64))
            far = (x0 + 400) * 16 if side == "left" else (x0 - 400) * 16
            third = (far, r.randrange(100 * 16, 156 * 16))
        else:
            y0 = band * 64
            gp.scissor(c, 0, y0, W - 1, y0 + 63)
            lo, hi = (y0 + 8) * 16, (y0 + 56) * 16
            a = (r.randrange(-64, 16), r.randrange(lo, hi))
            b = (W * 16 + r.randrange(-16, 64), r.randrange(lo, hi))
            far = (y0 + 400) * 16 if side == "left" else (y0 - 400) * 16   # "left": the top edge
            third = (r.randrange(200 * 16, 312 * 16), far)
        edges.append((frame, band, a, b, third))
        c.reg(gp.PRIM, gp.TRIANGLE | gp.AA1)
        gp.color(c, 0xFF, 0xFF, 0xFF, 0x80)
        c.reg(gp.XYOFFSET_1, OFFSET | (OFFSET << 32))  # So that vertices can be left of or above 0
        for x, y in (a, b, third):
            gp.vertex(c, x + OFFSET, y + OFFSET)
        c.reg(gp.XYOFFSET_1, 0)
    c.read(gp.FRAME_PAGE, gp.PSMCT32)
blob = c.bytes()
gp.WORK.mkdir(parents=True, exist_ok=True)
emu = gp.run_in_emulator(blob, "aa1ask")
gp.RESULTS = pathlib.Path("build/aa1")
ps2 = gp.run_on_ps2("ask-" + name, blob, "192.168.1.251")
n = W * H
unpack = lambda raw: [struct.unpack(f"<{n}I", raw[i * n * 4:(i + 1) * n * 4]) for i in range(frames)]
pickle.dump((kind, side, edges, unpack(ps2), unpack(emu)), open(f"build/aa1/{name}.pkl", "wb"))
P, E = unpack(ps2), unpack(emu)
print("differing pixels:", sum(p != e for f in range(frames) for p, e in zip(P[f], E[f])), "of", frames * n)
