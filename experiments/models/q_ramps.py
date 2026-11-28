"""Q on its own across a triangle: right triangles up to 500 pixels wide through a scissor 2
rows high over the checker texture with bilinear filtering, S the same float at every corner
and Q one float at the left corners and another at the right, so that U = S / Q shows what Q
is at every pixel. Scores rules for Q: how many bits of each value are kept, what its gradient
is cut to, and how S / Q is rounded. ramps are (x0, width, height, s, q0, q1)."""
import sys, random, hashlib, struct, subprocess, time, importlib, collections
from fractions import Fraction
from math import floor
sys.path.insert(0, "experiments/models")
from gs_ask import gp, KEEP
from sprite_steps import red_of
dp = importlib.import_module("depth-products")
ROWS = 128
def f32(x): return struct.unpack("<f", struct.pack("<f", x))[0]
def bits(x): return struct.unpack("<I", struct.pack("<f", x))[0]
def make(count=256, seed="q ramps", whole=False):
    rng = random.Random(seed); out = []
    for i in range(count):
        w = rng.randrange(2500, 8000); x0 = rng.randrange(0, 64)
        if whole: s = f32(rng.randrange(2, 12) / 2); q0 = f32(rng.randrange(128, 512) / 256); q1 = f32(rng.randrange(128, 512) / 256)
        else: s = f32(rng.uniform(1.0, 6.0)); q0 = f32(rng.uniform(0.5, 2.0)); q1 = f32(rng.uniform(0.5, 2.0))
        out.append((x0, w, rng.choice([64, 128, 224]), s, q0, q1))
    return out
def commands_for(ramps):
    c = gp.Commands(); gp.setup(c); gp.clear(c); gp.textured(c, gp.checker_texture(), True)
    for i, (x0, w, h, s, q0, q1) in enumerate(ramps):
        y = (i % ROWS) * 2
        gp.scissor(c, 0, y, gp.WIDTH - 1, y + 1); c.reg(gp.PRIM, gp.TRIANGLE | gp.TEXTURED)
        for x, yy, q in ((x0, y * 16, q0), (x0 + w, y * 16, q1), (x0, y * 16 + h, q0)):
            c.reg(gp.RGBAQ, 0x80808080 | (bits(q) << 32))
            c.reg(gp.ST, bits(s) | (bits(f32(8 / 1024 * q)) << 32)); gp.vertex(c, x, yy)
    c.read(gp.FRAME_PAGE, gp.PSMCT32); return c.bytes()
def ask(ramps, emulator=False):
    out = []
    for at in range(0, len(ramps), ROWS):
        blob = commands_for(ramps[at:at + ROWS]); kept = KEEP / ("qramps-" + hashlib.sha1(blob).hexdigest()[:16] + ".bin")
        if emulator: raw = gp.run_in_emulator(blob, "qramps")
        else:
            if not kept.exists():
                gp.build_probe()
                for attempt in range(4):
                    (gp.WORK / "probe.cmd").write_bytes(blob); (gp.WORK / "probe.out").unlink(missing_ok=True)
                    subprocess.run([gp.ROOT / "scripts/ps2link", "--reset", "--host", "192.168.1.251", "--root", gp.WORK, "--marker", "gs_probe finished", "--timeout", "60", "gs_probe.elf"], capture_output=True, text=True)
                    f = gp.WORK / "probe.out"
                    if f.exists() and f.stat().st_size == gp.WIDTH * gp.HEIGHT * 4: break
                    time.sleep(3)
                kept.write_bytes((gp.WORK / "probe.out").read_bytes())
            raw = kept.read_bytes()
        px = struct.unpack(f"<{gp.WIDTH * gp.HEIGHT}I", raw)
        for i in range(len(ramps[at:at + ROWS])): out.append([px[(i * 2) * gp.WIDTH + x] & 255 for x in range(gp.WIDTH)])
    return out
def exponent(x): return (bits(x) >> 23 & 255) - 127
def scaled(x, e): return int(Fraction(x) * (1 << 30 - e))
def rule(keep_q, unit, keep_s=15, divide="floor"):
    """U at pixel x of a ramp, in sixteenths of a texel: Q kept to `keep_q` bits from its
    largest's first, stepped by a gradient cut to `unit` of the fixed-point units a sixteenth."""
    def u_at(ramp, x):
        x0, w, h, s, q0, q1 = ramp; es = exponent(s); eq = max(exponent(q0), exponent(q1))
        cs = 1 << (31 - keep_s); cq = 1 << (31 - keep_q)
        S = scaled(s, es) // cs * cs; a, b = scaled(q0, eq) // cq * cq, scaled(q1, eq) // cq * cq
        g = dp.through_tangent((b - a) * h, w * h); g = dp.trunc(Fraction(g, unit)) * unit
        Q = a + g * (16 * x - x0)
        value = Fraction(S, Q) * Fraction(2, 1) ** (es - eq) * 1024
        return floor(value) if divide == "floor" else floor(value + Fraction(1, 2))
    return u_at
def fits(ramps, reds, u_at):
    ok = 0
    for ramp, red in zip(ramps, reds):
        x0, w = ramp[0], ramp[1]
        ok += all(red_of(u_at(ramp, x)) == red[x] for x in range(-(-x0 // 16), min(511, (x0 + w - 1) // 16) + 1))
    return ok
if __name__ == "__main__":
    for whole in (True, False):
        ramps = make(whole=whole); reds = ask(ramps)
        print("Q and S %s:" % ("of few bits" if whole else "any floats"))
        res = []
        for keep_q in (13, 14, 15, 16, 17, 18, 20, 24):
            for unit in (1, 4, 16, 64, 256):
                res.append((fits(ramps, reds, rule(keep_q, unit)), keep_q, unit))
        for ok, keep_q, unit in sorted(res, reverse=True)[:6]: print("   Q kept to %d bits, gradient cut to %d units: %d of %d ramps" % (keep_q, unit, ok, len(ramps)), flush=True)
