"""Sprites whose S values are any floats, not whole sixteenths of a texel: whether the rule
found on whole ones (sprite-st.py) holds, and if not what does. S(x) is worked out in fixed
point at the larger value's exponent, as the emulator's scaled() has it."""
import sys, random, struct, hashlib, subprocess, time, collections, importlib
from fractions import Fraction
from math import floor
sys.path.insert(0, "experiments/models")
from gs_ask import gp, KEEP
from sprite_steps import red_of, ROWS
su = importlib.import_module("sprite-uv"); dp = importlib.import_module("depth-products")
def f32(x): return struct.unpack("<f", struct.pack("<f", x))[0]
def bits(x): return struct.unpack("<I", struct.pack("<f", x))[0]
def make(count=256, seed="st floats"):
    rng = random.Random(seed); out = []
    for i in range(count):
        w = rng.randrange(2500, 8000); x0 = rng.randrange(0, 64)
        s0 = f32(rng.uniform(0.05, 6.0)); s1 = f32(s0 + rng.uniform(0.3, min(10.0, 2 * w / 1024)))
        a = [(x0, s0), (x0 + w, s1)]
        if i & 1: a = [(a[1][0], a[0][1]), (a[0][0], a[1][1])]
        if i & 2: a = [(a[0][0], a[1][1]), (a[1][0], a[0][1])]
        out.append(tuple(a))
    return out
def commands_for(sprites):
    c = gp.Commands(); gp.setup(c); gp.clear(c); gp.textured(c, gp.checker_texture(), True)
    for i, ends in enumerate(sprites):
        y = (i % ROWS) * 2
        gp.scissor(c, 0, y, gp.WIDTH - 1, y + 1); c.reg(gp.PRIM, gp.SPRITE | gp.TEXTURED)
        for k, (x, s) in enumerate(ends):
            c.reg(gp.RGBAQ, 0x80808080 | (gp.as_float_bits(1.0) << 32))
            c.reg(gp.ST, bits(s) | (gp.as_float_bits(8 / 1024) << 32)); gp.vertex(c, x, y * 16 + 32 * k)
    c.read(gp.FRAME_PAGE, gp.PSMCT32); return c.bytes()
def ask(sprites):
    out = []
    for at in range(0, len(sprites), ROWS):
        blob = commands_for(sprites[at:at + ROWS]); kept = KEEP / ("stfloat-" + hashlib.sha1(blob).hexdigest()[:16] + ".bin")
        if not kept.exists():
            gp.build_probe()
            for attempt in range(4):
                (gp.WORK / "probe.cmd").write_bytes(blob); (gp.WORK / "probe.out").unlink(missing_ok=True)
                subprocess.run([gp.ROOT / "scripts/ps2link", "--reset", "--host", "192.168.1.251", "--root", gp.WORK, "--marker", "gs_probe finished", "--timeout", "60", "gs_probe.elf"], capture_output=True, text=True)
                f = gp.WORK / "probe.out"
                if f.exists() and f.stat().st_size == gp.WIDTH * gp.HEIGHT * 4: break
                time.sleep(3)
            kept.write_bytes((gp.WORK / "probe.out").read_bytes())
        px = struct.unpack(f"<{gp.WIDTH * gp.HEIGHT}I", kept.read_bytes())
        for i in range(len(sprites[at:at + ROWS])): out.append([px[(i * 2) * gp.WIDTH + x] & 255 for x in range(gp.WIDTH)])
    return out
def scaled(s, exponent): return int(Fraction(s) * (1 << 30 - exponent))        # exact: a float has 24 bits
def exponent_of(s): return floor(Fraction(s)).bit_length() - 1 if s >= 1 else -((1 / Fraction(s)).__ceil__().bit_length() - 1) - (0 if Fraction(s).numerator & (Fraction(s).numerator - 1) else 0)
def rule(step_unit=4, pieces=None):
    """S at a place along the sprite, in sixteenths of a texel of the 64-texel texture."""
    def u_at(ends, pos):
        (x0, s0), (x1, s1) = ends; e = max(bits(s0) >> 23 & 255, bits(s1) >> 23 & 255) - 127
        a, b = scaled(s0, e), scaled(s1, e); w = x1 - x0; sign = 1 if w > 0 else -1
        if pieces is None: g = dp.through_tangent((b - a) * sign, abs(w))
        else:
            d = (b - a) * sign; m = abs(d); lo = m % (1 << pieces); sg = 1 if d >= 0 else -1
            g = sg * (dp.through_tangent(m - lo, abs(w)) + dp.through_tangent(lo, abs(w)))
        g = su.trunc(Fraction(g, step_unit)) * step_unit
        value = a + g * (pos - x0)
        return floor(Fraction(value * 1024, 1 << 30 - e))
    return u_at
if __name__ == "__main__":
    sprites = make(); reds = ask(sprites)
    def fit(u_at):
        ok = 0
        for ends, red in zip(sprites, reds):
            lo, hi = sorted((ends[0][0], ends[1][0]))
            ok += all(red_of(u_at(ends, 16 * x)) == red[x] for x in range(max(0, -(-lo // 16)), min(511, (hi - 1) // 16) + 1))
        return ok
    for unit in (1, 2, 4, 8, 16, 32, 64, 128): print("gradient cut to %3d of the fixed-point units a sixteenth: %d of %d sprites" % (unit, fit(rule(unit)), len(sprites)), flush=True)
