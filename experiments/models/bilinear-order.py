"""How bilinear filtering rounds when all four texels differ: a 64x64 texture of random colours
and a frame of 16,384 sprites 4 pixels by 2, each at one U and V of its own, in sixteenths.
The checker and coordinate textures can't tell the candidates apart, as their colours vary one
way only. Scores: one shift at the end; across first, cut, then down; down first, cut, then
across; and each of those with the cut rounded. Usage: bilinear-order.py"""
import sys, random, importlib, hashlib, subprocess, struct, time
sys.path.insert(0, "experiments/models")
sg = importlib.import_module("stq_grid"); gp = sg.gp
def texture():
    rng = random.Random("bilinear order texture"); return [rng.randrange(1 << 24) | (0x80 << 24) for _ in range(4096)]
def places():
    rng = random.Random("bilinear order"); return [(rng.randrange(8, 62 * 16), rng.randrange(8, 62 * 16)) for _ in range(sg.PER)]
def commands():
    c = gp.Commands(); gp.setup(c); gp.clear(c); gp.textured(c, texture(), True)
    gp.scissor(c, 0, 0, gp.WIDTH - 1, gp.HEIGHT - 1); c.reg(gp.PRIM, gp.SPRITE | gp.TEXTURED | gp.USE_UV); gp.color(c, 0x80, 0x80, 0x80)
    for i, (u, v) in enumerate(places()):
        x, y = (i % 128) * 4, (i // 128) * 2
        for vx, vy in ((x, y), (x + 4, y + 2)):
            c.reg(gp.UV, u | (v << 16)); gp.vertex(c, vx * 16, vy * 16)
    c.read(gp.FRAME_PAGE, gp.PSMCT32); return c.bytes()
def console(blob):
    kept = sg.KEEP / ("bilinear-" + hashlib.sha1(blob).hexdigest()[:16] + ".bin")
    if not kept.exists():
        gp.build_probe(); (gp.WORK / "probe.cmd").write_bytes(blob); (gp.WORK / "probe.out").unlink(missing_ok=True)
        subprocess.run([gp.ROOT / "scripts/ps2link", "--reset", "--host", "192.168.1.251", "--root", gp.WORK, "--marker", "gs_probe finished", "--timeout", "120", "gs_probe.elf"], capture_output=True, text=True)
        kept.write_bytes((gp.WORK / "probe.out").read_bytes())
    return kept.read_bytes()
RULES = {
    "one shift at the end": lambda a, b, c, d, wu, wv: ((a * (16 - wu) + b * wu) * (16 - wv) + (c * (16 - wu) + d * wu) * wv) >> 8,
    "across, cut, then down": lambda a, b, c, d, wu, wv: ((((a * (16 - wu) + b * wu) >> 4) * (16 - wv) + ((c * (16 - wu) + d * wu) >> 4) * wv) >> 4),
    "down, cut, then across": lambda a, b, c, d, wu, wv: ((((a * (16 - wv) + c * wv) >> 4) * (16 - wu) + ((b * (16 - wv) + d * wv) >> 4) * wu) >> 4),
    "across, rounded, then down": lambda a, b, c, d, wu, wv: ((((a * (16 - wu) + b * wu + 8) >> 4) * (16 - wv) + ((c * (16 - wu) + d * wu + 8) >> 4) * wv) >> 4),
    "down, rounded, then across": lambda a, b, c, d, wu, wv: ((((a * (16 - wv) + c * wv + 8) >> 4) * (16 - wu) + ((b * (16 - wv) + d * wv + 8) >> 4) * wu) >> 4),
    "differences: a + (b-a)wu>>4, then down": lambda a, b, c, d, wu, wv: (lambda t, m: t + (((m - t) * wv) >> 4))(a + (((b - a) * wu) >> 4), c + (((d - c) * wu) >> 4)),
    "differences: down, then across": lambda a, b, c, d, wu, wv: (lambda l, r: l + (((r - l) * wu) >> 4))(a + (((c - a) * wv) >> 4), b + (((d - b) * wv) >> 4)),
}
if __name__ == "__main__":
    blob = commands(); raw = console(blob); emu = gp.run_in_emulator(blob, "bilinear")
    px = struct.unpack(f"<{gp.WIDTH * gp.HEIGHT}I", raw); ex = struct.unpack(f"<{gp.WIDTH * gp.HEIGHT}I", emu); tex = texture()
    got = [px[(i // 128) * 2 * gp.WIDTH + (i % 128) * 4 + 1] & 0xFFFFFF for i in range(sg.PER)]
    print("the emulator matches %d of %d sprites" % (sum(got[i] == ex[(i // 128) * 2 * gp.WIDTH + (i % 128) * 4 + 1] & 0xFFFFFF for i in range(sg.PER)), sg.PER))
    for name, rule in RULES.items():
        ok = 0
        for (u, v), colour in zip(places(), got):
            fu, fv = u - 8, v - 8; iu, iv, wu, wv = fu >> 4, fv >> 4, fu & 15, fv & 15
            t = [tex[(iv + dv) * 64 + iu + du] for dv in (0, 1) for du in (0, 1)]
            ok += all(rule(*[(x >> s) & 255 for x in t], wu, wv) == (colour >> s) & 255 for s in (0, 8, 16))
        print("%-40s %d of %d" % (name, ok, sg.PER))
