"""lod_ramps.py turned on its side: which row a triangle's level of detail takes its Q from.
Triangles 4 to 14 rows short of the frame's height, each seen through a scissor 4 pixels wide,
Q one float along the top edge and another at the bottom corner, so it varies down the screen
alone. Prints which rows the level of detail steps at, and how far each is from the row where Q
as the division has it crosses into the next 1/128 of its mantissa.
Usage: lod_columns.py"""
import sys, random, hashlib, struct, subprocess, time, importlib, collections
from fractions import Fraction
from math import floor
sys.path.insert(0, "experiments/models")
lr = importlib.import_module("lod_ramps"); lg = lr.lg; gp = lg.gp
def make(count=128, seed="lod columns"):
    rng = random.Random(seed); out = []
    for i in range(count):
        y0 = rng.randrange(0, 64); h = rng.randrange(3000, 3900); q0 = lg.f32(rng.uniform(1.0, 1.6)); q1 = lg.f32(q0 * rng.uniform(1.05, 1.25))
        if i & 1: q0, q1 = q1, q0
        out.append((y0, h, rng.choice((0, 3, 8, 13)), q0, q1, 96 + rng.randrange(16), i % 3))
    return out
def commands_for(ramps):
    c = gp.Commands(); gp.setup(c); gp.clear(c); gp.marked_levels(c); c.reg(gp.CLAMP_1, 0)
    for i, (y0, h, fx, q0, q1, k, shape) in enumerate(ramps):
        x = i * 4
        gp.scissor(c, x, 0, x + 3, gp.HEIGHT - 1); c.reg(gp.TEX1_1, (6 << 2) | (3 << 6) | (3 << 19) | (k << 32)); c.reg(gp.PRIM, gp.TRIANGLE | gp.TEXTURED)
        left = x * 16 - 64 - fx
        # Three shapes: the long edge on the right, on the left, and the vertices in another order
        corners = [((left, y0, q0), (left + 16000, y0, q0), (left, y0 + h, q1)), ((left + 200, y0, q0), (left - 16000, y0, q0), (left + 200, y0 + h, q1)), ((left, y0 + h, q1), (left, y0, q0), (left + 16000, y0, q0))][shape]
        for vx, vy, q in corners:
            st = lg.bits(lg.f32(0.0078125 * q)); c.reg(gp.RGBAQ, 0x80808080 | (lg.bits(q) << 32)); c.reg(gp.ST, st | (st << 32)); gp.vertex(c, max(vx, 0) if False else vx, vy)
    c.read(gp.FRAME_PAGE, gp.PSMCT32); return c.bytes()
def ask(ramps, emulator=False):
    blob = commands_for(ramps); kept = lg.KEEP / ("lodcolumns-" + hashlib.sha1(blob).hexdigest()[:16] + ".bin")
    if emulator: raw = gp.run_in_emulator(blob, "lodcolumns")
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
    return [[[lg.BLUES.get(px[y * gp.WIDTH + i * 4 + column] >> 16 & 255) if px[y * gp.WIDTH + i * 4 + column] >> 24 else None for y in range(gp.HEIGHT)] for column in range(4)] for i in range(len(ramps))]
def model(ramp):
    """The level of detail at each row, were Q taken at that row."""
    y0, h, fx, q0, q1, k, shape = ramp; e = max(lr.exponent(q0), lr.exponent(q1))
    a, b = [floor(Fraction(q) * (1 << 30 - e)) >> 16 << 16 for q in (q0, q1)]
    g = int(Fraction(b - a, h) / 4) * 4
    return [lr.lod_of((0, 0, 0, q0, q1, k), max(min(a, b), min(max(a, b), a + g * (16 * y - y0))), e) for y in range(gp.HEIGHT)]
if __name__ == "__main__":
    ramps = make(); frames = ask(ramps); emu = ask(ramps, True)
    print("the emulator matches %d of %d pixels" % (sum(a == b for fa, fb in zip(frames, emu) for ca, cb in zip(fa, fb) for a, b in zip(ca, cb)), 128 * 4 * gp.HEIGHT))
    parity = collections.Counter(); offsets = collections.defaultdict(collections.Counter); columns_same = 0
    for ramp, columns in zip(ramps, frames):
        columns_same += all(c == columns[0] for c in columns)
        col = columns[1]; mod = model(ramp); y0, h = ramp[0], ramp[1]; first, last = -(-y0 // 16) + 2, (y0 + h) // 16 - 12
        crossings = [y for y in range(first, last) if mod[y] != mod[y - 1]]
        for y in range(first, last):
            if col[y] != col[y - 1] and None not in (col[y], col[y - 1]):
                parity[y & 3] += 1
                near = min(crossings, key=lambda m: abs(m - y))
                if mod[near] == col[y]: offsets["shape %d, %s" % (ramp[6], "Q rising" if ramp[4] > ramp[3] else "Q falling")][y - near] += 1
    print("triangles whose 4 columns are the same:", columns_same, "of", len(ramps))
    print("the level of detail steps at a row whose y mod 4 is:", dict(sorted(parity.items())))
    for key in sorted(offsets): print("  ", key, "the console's step less the row where Q crosses:", dict(sorted(offsets[key].items())))
