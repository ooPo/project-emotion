"""The GS's level of detail as a function of Q, read whole: a frame of 16,384 sprites 4 pixels
wide and 2 tall, one for each 15-bit mantissa of Q from 1 to 2, over gs-probe's marked levels
(blue is 36 times the level) with MMIN of 3, which blends the nearest texels of two levels by
the level of detail's fraction, so blue says the level of detail in sixteenths of a level.
ask(qs, l, k) -> for each Q, a float, the level of detail drawn, in sixteenths, or None where
blue isn't one a blend of two neighbouring levels gives. Usage: lod_grid.py"""
import sys, struct, hashlib, subprocess, time, importlib
sys.path.insert(0, "experiments/models")
from gs_ask import gp, KEEP
PER = 128 * 128
def f32(x): return struct.unpack("<f", struct.pack("<f", x))[0]
def bits(x): return struct.unpack("<I", struct.pack("<f", x))[0]
BLUES = {36 * n + ((36 * f) >> 4): 16 * n + f for n in range(7) for f in range(16) if 16 * n + f <= 96}
def commands_for(qs, l, k, mmin=3):
    c = gp.Commands(); gp.setup(c); gp.clear(c); gp.marked_levels(c); c.reg(gp.CLAMP_1, 0)
    c.reg(gp.TEX1_1, (6 << 2) | (mmin << 6) | (l << 19) | ((k & 0xFFF) << 32))
    gp.scissor(c, 0, 0, gp.WIDTH - 1, gp.HEIGHT - 1); c.reg(gp.PRIM, gp.SPRITE | gp.TEXTURED)
    for i, q in enumerate(qs):
        x, y = (i % 128) * 4, (i // 128) * 2; st = bits(f32(0.0078125 * q))       # Half a texel of the smallest level
        for vx, vy in ((x, y), (x + 4, y + 2)):
            c.reg(gp.RGBAQ, 0x80808080 | (bits(q) << 32)); c.reg(gp.ST, st | (st << 32)); gp.vertex(c, vx * 16, vy * 16)
    c.read(gp.FRAME_PAGE, gp.PSMCT32); return c.bytes()
def ask(qs, l, k, emulator=False, mmin=3, raw_blue=False):
    out = []
    for at in range(0, len(qs), PER):
        part = qs[at:at + PER]; blob = commands_for(part, l, k, mmin)
        kept = KEEP / ("lod-" + hashlib.sha1(blob).hexdigest()[:16] + ".bin")
        if emulator: raw = gp.run_in_emulator(blob, "lod")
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
        blues = [px[(i // 128) * 2 * gp.WIDTH + (i % 128) * 4 + 1] >> 16 & 255 for i in range(len(part))]
        out += blues if raw_blue else [BLUES.get(b) for b in blues]
    return out
FRAMES = [(3, 6 * 16), (3, 8 * 16), (2, 72), (1, 48), (0, 48)]       # (L, K in sixteenths)
def octave(): return [f32((16384 + m) / 16384) for m in range(16384)]
if __name__ == "__main__":
    from math import log2
    for l, k in FRAMES:
        qs = octave(); lods = ask(qs, l, k); emu = ask(qs, l, k, True)
        steps = [(m, lods[m]) for m in range(1, 16384) if lods[m] != lods[m - 1]]
        print("L %d, K %g: %d values not a blend of neighbours; %d changes; the emulator agrees on %d of 16384" % (l, k / 16, sum(v is None for v in lods), len(steps), sum(a == b for a, b in zip(lods, emu))))
        print("   first changes (mantissa, new level of detail in 16ths, exact K - 2^L log2 Q there):", [(m, v, round(k - (16 << l) * log2(1 + m / 16384), 3)) for m, v in steps[:10]])
