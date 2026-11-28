"""Reads the gradient a PS2 steps a sprite's U by, to a fraction of its last place: sprites two
rows tall and hundreds of pixels wide over gs-probe's checker texture with bilinear filtering,
where red is the weight of the texel to the right, so U shows to a sixteenth of a texel at every
pixel. gradients(sprites) -> for each (x0, x1, u0, u1), in sixteenths, first vertex first, the
(least, most) gradient per sixteenth of a pixel, as Fractions, that give every pixel drawn."""
import sys, random, hashlib, pickle, struct, subprocess, time
from fractions import Fraction
from math import floor
sys.path.insert(0, "experiments/models")
from gs_ask import gp, KEEP
ROWS = 128
def commands_for(sprites, st=False):
    c = gp.Commands(); gp.setup(c); gp.clear(c)
    gp.textured(c, gp.checker_texture(), True)
    for i, (x0, x1, u0, u1) in enumerate(sprites):
        y = (i % ROWS) * 2
        gp.scissor(c, 0, y, gp.WIDTH - 1, y + 1)
        if st:      # S and T as floats, U / 1024 and V / 1024 for the 64-texel texture, with Q of 1
            c.reg(gp.PRIM, gp.SPRITE | gp.TEXTURED)
            for x, u, yy in ((x0, u0, y * 16), (x1, u1, y * 16 + 32)):
                c.reg(gp.RGBAQ, 0x80808080 | (gp.as_float_bits(1.0) << 32))
                c.reg(gp.ST, gp.as_float_bits(u / 1024) | (gp.as_float_bits(8 / 1024) << 32)); gp.vertex(c, x, yy)
            continue
        c.reg(gp.PRIM, gp.SPRITE | gp.TEXTURED | gp.USE_UV)
        gp.color(c, 0x80, 0x80, 0x80)
        c.reg(gp.UV, u0 | (8 << 16)); gp.vertex(c, x0, y * 16)
        c.reg(gp.UV, u1 | (8 << 16)); gp.vertex(c, x1, y * 16 + 32)
    c.read(gp.FRAME_PAGE, gp.PSMCT32)
    return c.bytes()
def ask(sprites, st=False):
    out = []
    for at in range(0, len(sprites), ROWS):
        blob = commands_for(sprites[at:at + ROWS], st)
        kept = KEEP / ("sprites-" + hashlib.sha1(blob).hexdigest()[:16] + ".bin")
        if not kept.exists():
            gp.build_probe()
            for attempt in range(4):
                (gp.WORK / "probe.cmd").write_bytes(blob); (gp.WORK / "probe.out").unlink(missing_ok=True)
                subprocess.run([gp.ROOT / "scripts/ps2link", "--reset", "--host", "192.168.1.251", "--root", gp.WORK, "--marker", "gs_probe finished", "--timeout", "60", "gs_probe.elf"], capture_output=True, text=True)
                f = gp.WORK / "probe.out"
                if f.exists() and f.stat().st_size == gp.WIDTH * gp.HEIGHT * 4: break
                time.sleep(3)
            kept.write_bytes((gp.WORK / "probe.out").read_bytes())
        raw = kept.read_bytes(); px = struct.unpack(f"<{gp.WIDTH * gp.HEIGHT}I", raw)
        for i in range(len(sprites[at:at + ROWS])): out.append([px[(i * 2) * gp.WIDTH + x] & 255 for x in range(gp.WIDTH)])
    return out
def red_of(u):
    u -= 8; w = u & 15; odd = (u >> 4) & 1
    return ((255 * (16 - w) if odd else 255 * w) * 16) >> 8
def gradients(sprites):
    """For each sprite, the range of gradients g with red_of(u0 + floor(g * (16 x - x0))) the red
    drawn at every pixel x: found by narrowing around the exact one."""
    out = []
    for (x0, x1, u0, u1), reds in zip(sprites, ask(sprites)):
        lo_x, hi_x = sorted((x0, x1)); xs = range(-(-lo_x // 16), (hi_x - 1) // 16 + 1)
        exact = Fraction(u1 - u0, x1 - x0)
        # each pixel allows g * d in a union of unit intervals; walk candidates in steps of 2^-20
        def fits(g): return all(red_of(u0 + floor(g * (16 * x - x0))) == reds[x] for x in xs if 0 <= x < gp.WIDTH)
        step = Fraction(1, 1 << 21); good = [k for k in range(-400, 401) if fits(exact + k * step)]
        out.append((exact + min(good) * step, exact + max(good) * step) if good else None)
    return out
if __name__ == "__main__":
    rng = random.Random("sprite steps"); sprites = []
    for _ in range(ROWS):
        w = rng.randrange(3000, 8000); x0 = rng.randrange(0, 64); du = rng.randrange(-2 * w, 2 * w) // 1
        u0 = rng.randrange(4096, 8192); a = (x0, x0 + w, u0, max(0, min(16383, u0 + du)))
        sprites.append(a if rng.random() < 0.5 else (a[1], a[0], a[3], a[2]))
    for s, g in zip(sprites, gradients(sprites)):
        exact = Fraction(s[3] - s[2], s[1] - s[0])
        if g is None: print(s, "nothing fits"); continue
        print("span %6d du %6d: the gradient * 2^15 is %.3f exactly; the console's between %.3f and %.3f (cut to 15 bits: %d)" % (s[1] - s[0], s[3] - s[2], float(exact * 32768), float(g[0] * 32768), float(g[1] * 32768), int(exact * 32768)))
