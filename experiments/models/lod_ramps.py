"""Where across a triangle the GS takes the Q its level of detail comes from: right triangles
up to 500 pixels wide through a scissor 2 rows high, Q one float at the left corners and another
at the right, over gs-probe's marked levels with MMIN of 3 and L of 3, so each pixel's blue is
its level of detail in sixteenths, and that says which 1/128 of its mantissa the Q behind it was
in (lod_grid.py). Beside each pixel where the level of detail steps, the pixel where Q as the
division has it (q-gradient.py) crosses into that 1/128.
ramps are (x0, width, height, q0, q1, k). Usage: lod_ramps.py"""
import sys, random, hashlib, struct, subprocess, time, importlib, collections, pickle
from fractions import Fraction
from math import floor
sys.path.insert(0, "experiments/models")
lg = importlib.import_module("lod_grid"); gp = lg.gp
ROWS = 128
STEPS = [v >> 24 for v in pickle.load(open("build/gs-ask/lod-packed.pkl", "rb"))]      # L of 3's
def exponent(x): return (lg.bits(x) >> 23 & 255) - 127
def make(count=128, seed="lod ramps"):
    rng = random.Random(seed); out = []
    for i in range(count):
        w = rng.randrange(2500, 8000); x0 = rng.randrange(0, 64); q0 = lg.f32(rng.uniform(1.0, 1.6)); q1 = lg.f32(q0 * rng.uniform(1.05, 1.25))
        if i & 1: q0, q1 = q1, q0
        out.append((x0, w, rng.choice([64, 128, 224]), q0, q1, 96 + rng.randrange(16)))
    return out
def commands_for(ramps, mmin=3):
    c = gp.Commands(); gp.setup(c); gp.clear(c); gp.marked_levels(c); c.reg(gp.CLAMP_1, 0)
    for i, (x0, w, h, q0, q1, k) in enumerate(ramps):
        y = (i % ROWS) * 2
        gp.scissor(c, 0, y, gp.WIDTH - 1, y + 1); c.reg(gp.TEX1_1, (6 << 2) | (mmin << 6) | (3 << 19) | (k << 32)); c.reg(gp.PRIM, gp.TRIANGLE | gp.TEXTURED)
        for x, yy, q in ((x0, y * 16, q0), (x0 + w, y * 16, q1), (x0, y * 16 + h, q0)):
            st = lg.bits(lg.f32(0.0078125 * q)); c.reg(gp.RGBAQ, 0x80808080 | (lg.bits(q) << 32)); c.reg(gp.ST, st | (st << 32)); gp.vertex(c, x, yy)
    c.read(gp.FRAME_PAGE, gp.PSMCT32); return c.bytes()
def ask(ramps, emulator=False):
    blob = commands_for(ramps); kept = lg.KEEP / ("lodramps-" + hashlib.sha1(blob).hexdigest()[:16] + ".bin")
    if emulator: raw = gp.run_in_emulator(blob, "lodramps")
    else:
        if not kept.exists():
            gp.build_probe()
            for attempt in range(4):
                (gp.WORK / "probe.cmd").write_bytes(blob); (gp.WORK / "probe.out").unlink(missing_ok=True)
                subprocess.run([gp.ROOT / "scripts/ps2link", "--reset", "--host", "192.168.1.251", "--root", gp.WORK, "--marker", "gs_probe finished", "--timeout", "120", "gs_probe.elf"], capture_output=True, text=True)
                f = gp.WORK / "probe.out"
                if f.exists() and f.stat().st_size == gp.WIDTH * gp.HEIGHT * 4: break
                time.sleep(3)
            kept.write_bytes((gp.WORK / "probe.out").read_bytes()); time.sleep(5)
        raw = kept.read_bytes()
    px = struct.unpack(f"<{gp.WIDTH * gp.HEIGHT}I", raw)
    return [[[lg.BLUES.get(px[(i * 2 + row) * gp.WIDTH + x] >> 16 & 255) if px[(i * 2 + row) * gp.WIDTH + x] >> 24 else None for x in range(gp.WIDTH)] for row in (0, 1)] for i in range(len(ramps))]
def q_at(ramp, x16, y16=0):
    """Q, scaled, at a place in sixteenths of a pixel from the first vertex's row: the plane the
    division's Q follows, the gradient cut to 4 units."""
    x0, w, h, q0, q1, k = ramp; e = max(exponent(q0), exponent(q1))
    a, b = [floor(Fraction(q) * (1 << 30 - e)) >> 16 << 16 for q in (q0, q1)]
    g = int(Fraction(b - a, w) / 4) * 4
    return a + g * (x16 - x0), e
def lod_of(ramp, q, e):
    q = q >> 14 << 14; top = q.bit_length() - 1; bucket = (q >> (top - 7)) & 127
    return ramp[5] - (top + e - 30) * 128 - STEPS[bucket]
if __name__ == "__main__":
    ramps = make(); rows = ask(ramps); offsets = collections.Counter(); parity = collections.Counter(); same_rows = 0
    for ramp, (top_row, bottom_row) in zip(ramps, rows):
        same_rows += top_row == bottom_row
        x0, w = ramp[0], ramp[1]; first, last = -(-x0 // 16) + 1, min(510, (x0 + w - 1) // 16 - 1)
        model = [lod_of(ramp, *q_at(ramp, 16 * x)) for x in range(512)]
        con = [x for x in range(first + 1, last) if top_row[x] != top_row[x - 1] and None not in (top_row[x], top_row[x - 1])]
        mod = [x for x in range(first + 1, last) if model[x] != model[x - 1]]
        for x in con:
            parity[x & 3] += 1
            near = min(mod, key=lambda m: abs(m - x)) if mod else None
            if near is not None and model[near] == top_row[x]: offsets[x - near] += 1
    print("ramps whose two rows are the same:", same_rows, "of", len(ramps))
    print("the level of detail steps at a pixel whose x mod 4 is:", dict(sorted(parity.items())))
    print("the console's step less the pixel where the division's Q crosses:", dict(sorted(offsets.items())))
