"""How the GS divides S by Q: sprites, whose Q is one value throughout, with S a ramp of whole
steps that the rule for S gives exactly, one Q to a sprite; and the relative error of 1/Q that
every pixel of the sprite agrees to. division(qs) -> for each Q (a float), the (least, most)
relative error e with U = floor(S * 1024 / Q * (1 - e)), or None where no one error fits."""
import sys, random, struct, hashlib, subprocess, time, importlib
from fractions import Fraction
from math import floor
sys.path.insert(0, "experiments/models")
from gs_ask import gp, KEEP
from sprite_steps import red_of, ROWS
dp = importlib.import_module("depth-products")
def bits(x): return struct.unpack("<I", struct.pack("<f", x))[0]
def sprite_for(q, i):
    """A sprite 6400 sixteenths wide (a power of two's quarter step: its reciprocal's bucket
    centre) whose U runs to about 12,000: S from 1/16 of the way."""
    w = 4104; x0 = 8 + (i % 4)
    s1 = floor(Fraction(q) * 11) + 1; s0 = Fraction(1, 4)            # few bits each, so nothing is cut
    return (x0, w, float(s0), float(s1), q)
def commands_for(sprites):
    c = gp.Commands(); gp.setup(c); gp.clear(c); gp.textured(c, gp.checker_texture(), True)
    for i, (x0, w, s0, s1, q) in enumerate(sprites):
        y = (i % ROWS) * 2
        gp.scissor(c, 0, y, gp.WIDTH - 1, y + 1); c.reg(gp.PRIM, gp.SPRITE | gp.TEXTURED)
        for k, (x, s) in enumerate(((x0, s0), (x0 + w, s1))):
            c.reg(gp.RGBAQ, 0x80808080 | (bits(q) << 32))
            c.reg(gp.ST, bits(s) | (bits(8 / 1024 * q) << 32)); gp.vertex(c, x, y * 16 + 32 * k)
    c.read(gp.FRAME_PAGE, gp.PSMCT32); return c.bytes()
def ask(sprites):
    out = []
    for at in range(0, len(sprites), ROWS):
        blob = commands_for(sprites[at:at + ROWS]); kept = KEEP / ("qdiv-" + hashlib.sha1(blob).hexdigest()[:16] + ".bin")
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
def s_at(sprite, x):
    """S at pixel x by the measured rule, exactly, as a Fraction."""
    x0, w, s0, s1, q = sprite; e = (max(bits(s0), bits(s1)) >> 23 & 255) - 127
    a = int(Fraction(s0) * (1 << 30 - e)); b = int(Fraction(s1) * (1 << 30 - e))
    g = dp.through_tangent(b - a, w) // 4 * 4
    return Fraction(a + g * (16 * x - x0), 1 << 30 - e)
def division(qs):
    sprites = [sprite_for(q, i) for i, q in enumerate(qs)]; reds = ask(sprites); out = []
    for sprite, red in zip(sprites, reds):
        x0, w, s0, s1, q = sprite; lo, hi = Fraction(-1), Fraction(1); ok = True
        for x in range(-(-x0 // 16) + 8, (x0 + w - 1) // 16 + 1):
            v = s_at(sprite, x) * 1024 / Fraction(q)
            ks = [k for k in range(-3, 4) if red_of(floor(v) + k) == red[x]]
            if not ks: ok = False; break
            u = floor(v) + min(ks, key=abs)
            lo = max(lo, (v - u - 1) / v); hi = min(hi, (v - u) / v)
        out.append((float(lo), float(hi)) if ok and lo < hi else None)
    return out
if __name__ == "__main__":
    qs = [1.0, 1.5, 1.25, 1.75, 3.0, 5.0, 7.0, 1.0 + 1 / 256, 1.0 + 3 / 512, 1.0 + 1 / 1024, 1.0 + 1 / 16384, 1.0 + 3 / 16384, 1.3333333730697632, 1.7, 0.6, 0.7, 2.2, 1.9999]
    qs += [1.0 + k / 512 for k in range(1, 40)] + [1.5 + k / 4096 for k in range(0, 40)]
    for q, e in zip(qs, division(qs)):
        m = Fraction(q); print("Q %.8f (%s): 1/Q's relative error %s" % (q, bin(bits(q) & 0x7FFFFF | 0x800000)[2:].rstrip("0") or "1", "fits no one error" if e is None else "between %.3f and %.3f parts in 2^16" % (e[0] * 65536, e[1] * 65536)))
