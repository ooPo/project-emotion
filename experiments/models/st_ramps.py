"""Reads the gradient a PS2 steps S by across a triangle: right triangles up to 500 pixels wide,
drawn through a scissor 2 rows high, over gs-probe's checker texture with bilinear filtering, S
at the corners u / 1024 as a float (so U in sixteenths of a texel is whole there), T held and Q
of 1. ramps are (x0, width, height, u0, u1, u2): the right angle's corner first, then the corner
across, then the corner below, in sixteenths. gradient(ramp, reds) -> the (least, most) gradient
for a sixteenth of a pixel that gives every pixel of the top row."""
import sys, random, hashlib, struct, subprocess, time
from fractions import Fraction
from math import floor
sys.path.insert(0, "experiments/models")
from gs_ask import gp, KEEP
from sprite_steps import red_of
ROWS = 128
def commands_for(ramps, uv=False):
    c = gp.Commands(); gp.setup(c); gp.clear(c)
    gp.textured(c, gp.checker_texture(), True)
    for i, (x0, w, h, u0, u1, u2) in enumerate(ramps):
        y = (i % ROWS) * 2
        gp.scissor(c, 0, y, gp.WIDTH - 1, y + 1)
        c.reg(gp.PRIM, gp.TRIANGLE | gp.TEXTURED | (gp.USE_UV if uv else 0))
        for x, yy, u in ((x0, y * 16, u0), (x0 + w, y * 16, u1), (x0, y * 16 + h, u2)):
            if uv:
                gp.color(c, 0x80, 0x80, 0x80); c.reg(gp.UV, u | (8 << 16))
            else:
                c.reg(gp.RGBAQ, 0x80808080 | (gp.as_float_bits(1.0) << 32))
                c.reg(gp.ST, gp.as_float_bits(u / 1024) | (gp.as_float_bits(8 / 1024) << 32))
            gp.vertex(c, x, yy)
    c.read(gp.FRAME_PAGE, gp.PSMCT32)
    return c.bytes()
def ask(ramps, uv=False, emulator=False):
    out = []
    for at in range(0, len(ramps), ROWS):
        blob = commands_for(ramps[at:at + ROWS], uv)
        kept = KEEP / ("stramps-" + hashlib.sha1(blob).hexdigest()[:16] + ".bin")
        if emulator: raw = gp.run_in_emulator(blob, "stramps")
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
def columns(ramp):
    x0, w, h, u0, u1, u2 = ramp; lo, hi = sorted((x0, x0 + w))
    return range(max(0, -(-lo // 16)), min(gp.WIDTH - 1, (hi - 1) // 16) + 1)
def wrong(ramp, red, g, offset=0):
    x0 = ramp[0]; u0 = ramp[3]
    return sum(1 for x in columns(ramp) if red_of(u0 + floor(g * (16 * x - x0) + offset)) != red[x])
def gradient(ramp, red, step=Fraction(1, 1 << 22), span=240):
    exact = Fraction(ramp[4] - ramp[3], ramp[1])
    good = [k for k in range(-span, span + 1) if wrong(ramp, red, exact + k * step) == 0]
    return (exact + min(good) * step, exact + max(good) * step) if good else None
if __name__ == "__main__":
    rng = random.Random("st ramps"); ramps = []
    for _ in range(ROWS):
        w = rng.randrange(3000, 8000); x0 = rng.randrange(0, 64); u0 = rng.randrange(100, 4000); du = rng.randrange(500, min(2 * w, 12000))
        ramps.append((x0, w, rng.choice([64, 128, 160, 224]), u0, u0 + du, u0))
    st = ask(ramps); uv = ask(ramps, uv=True)
    print("rows the same with S as with U:", sum(1 for a, b in zip(st, uv) if a == b), "of", len(ramps))
    for kind, reds in (("S", st), ("U", uv)):
        for ramp, red in list(zip(ramps, reds))[:10]:
            g = gradient(ramp, red); e = Fraction(ramp[4] - ramp[3], ramp[1]) * 32768
            print("  %s: width %d height %d du %d: exact*2^15 %.3f; the console's %s" % (kind, ramp[1], ramp[2], ramp[4] - ramp[3], float(e), "none fits" if not g else "%.3f .. %.3f" % (float(g[0] * 32768), float(g[1] * 32768))))
