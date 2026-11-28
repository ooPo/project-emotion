"""The GS's S / Q for thousands of chosen pairs at a time: a frame of sprites 4 pixels wide and
2 tall, 16,384 of them, each with one S, T and Q throughout, over the checker texture with
bilinear filtering, so that red at a sprite's pixel shows U to a sixteenth of a texel, modulo
two texels. ask(pairs) -> for each (s, q), floats, the red drawn; wide=True draws over a texture
1,024 texels wide instead of 64."""
import sys, struct, hashlib, subprocess, time
from fractions import Fraction
from math import floor
sys.path.insert(0, "experiments/models")
from gs_ask import gp, KEEP
from sprite_steps import red_of
PER = 128 * 128
def f32(x): return struct.unpack("<f", struct.pack("<f", x))[0]
def bits(x): return struct.unpack("<I", struct.pack("<f", x))[0]
def commands_for(pairs, wide=False):
    c = gp.Commands(); gp.setup(c); gp.clear(c); gp.textured(c, gp.checker_texture(), True)
    if wide:        # 1,024 texels by 2, so that U shows S / Q sixteen times as finely
        gp.upload(c, gp.TEXTURE_PAGE * 32, 16, gp.PSMCT32, 1024, 2, [(0xFF if u & 1 else 0) | (0x80 << 24) for v in range(2) for u in range(1024)])
        c.reg(gp.TEX0_1, (gp.TEXTURE_PAGE * 32) | (16 << 14) | (gp.PSMCT32 << 20) | (10 << 26) | (1 << 30) | (1 << 34) | (1 << 35))
    gp.scissor(c, 0, 0, gp.WIDTH - 1, gp.HEIGHT - 1)
    c.reg(gp.PRIM, gp.SPRITE | gp.TEXTURED)
    for i, (s, q) in enumerate(pairs):
        x, y = (i % 128) * 4, (i // 128) * 2
        t = bits(f32(8 / 1024 * q))
        for vx, vy in ((x, y), (x + 4, y + 2)):
            c.reg(gp.RGBAQ, 0x80808080 | (bits(q) << 32)); c.reg(gp.ST, bits(s) | (t << 32)); gp.vertex(c, vx * 16, vy * 16)
    c.read(gp.FRAME_PAGE, gp.PSMCT32); return c.bytes()
def ask(pairs, emulator=False, wide=False):
    out = []
    for at in range(0, len(pairs), PER):
        part = pairs[at:at + PER]; blob = commands_for(part, wide)
        kept = KEEP / ("stq-" + hashlib.sha1(blob).hexdigest()[:16] + ".bin")
        if emulator: raw = gp.run_in_emulator(blob, "stq")
        else:
            if not kept.exists():
                gp.build_probe()
                for attempt in range(4):
                    (gp.WORK / "probe.cmd").write_bytes(blob); (gp.WORK / "probe.out").unlink(missing_ok=True)
                    subprocess.run([gp.ROOT / "scripts/ps2link", "--reset", "--host", "192.168.1.251", "--root", gp.WORK, "--marker", "gs_probe finished", "--timeout", "120", "gs_probe.elf"], capture_output=True, text=True)
                    f = gp.WORK / "probe.out"
                    if f.exists() and f.stat().st_size == gp.WIDTH * gp.HEIGHT * 4: break
                    time.sleep(3)
                kept.write_bytes((gp.WORK / "probe.out").read_bytes())
            raw = kept.read_bytes()
        px = struct.unpack(f"<{gp.WIDTH * gp.HEIGHT}I", raw)
        out += [px[(i // 128) * 2 * gp.WIDTH + (i % 128) * 4 + 1] & 255 for i in range(len(part))]
    return out
if __name__ == "__main__":
    import random, collections
    rng = random.Random("stq grid"); pairs = []
    for q in (1.0, 1.25, 1.5, 1.75, 3.0, 1.0 + 1 / 256, 1.0 + 1 / 512, 1.7, 0.7, 1.9999):
        pairs += [(f32(rng.randrange(1, 1 << 15) / 2048), f32(q)) for _ in range(1600)]
    pairs = pairs[:PER]
    reds = ask(pairs)
    by = collections.defaultdict(collections.Counter)
    for (s, q), red in zip(pairs, reds):
        v = Fraction(s) * 1024 / Fraction(q); ks = [k for k in range(-4, 5) if red_of(floor(v) + k) == red]
        by[q][min(ks, key=abs) if ks else None] += 1
    for q, c in by.items(): print("Q %.6f: console's U less the exact quotient's whole part: %s" % (q, dict(sorted(c.items(), key=lambda kv: str(kv[0])))))
