"""Why q-lines.py's frames come back at half red: sprites over a texture 1,024 texels by 2 whose
two rows are both the checker (and then one 1,024 by 4), with V at several places, bilinear and
nearest. Prints the red drawn where U is mid-texel on a red column, console beside emulator."""
import sys, importlib, hashlib, subprocess, struct
sys.path.insert(0, "experiments/models")
sg = importlib.import_module("stq_grid"); gp = sg.gp
VS = [-8, 0, 4, 8, 12, 16, 20, 24, 28, 32, 40]       # Sixteenths of a texel
def commands(height_log2, bilinear, st=None, u=24):
    c = gp.Commands(); gp.setup(c); gp.clear(c); gp.textured(c, gp.checker_texture(), bilinear)
    h = 1 << height_log2
    gp.upload(c, gp.TEXTURE_PAGE * 32, 16, gp.PSMCT32, 1024, h, [(0xFF if u & 1 else 0) | (0x80 << 24) for v in range(h) for u in range(1024)])
    c.reg(gp.TEX0_1, (gp.TEXTURE_PAGE * 32) | (16 << 14) | (gp.PSMCT32 << 20) | (10 << 26) | (height_log2 << 30) | (1 << 34) | (1 << 35))
    gp.scissor(c, 0, 0, gp.WIDTH - 1, gp.HEIGHT - 1)
    c.reg(gp.PRIM, gp.SPRITE | gp.TEXTURED | (0 if st else gp.USE_UV))
    gp.color(c, 0x80, 0x80, 0x80)
    for i, v in enumerate(VS):      # U mid-texel on a red column throughout
        for vx, vy in ((i * 8, 0), (i * 8 + 4, 2)):
            if st:      # The same through S, T and a Q of st
                c.reg(gp.RGBAQ, 0x80808080 | (sg.bits(sg.f32(st)) << 32))
                c.reg(gp.ST, sg.bits(sg.f32(u / 16 / 1024 * st)) | (sg.bits(sg.f32(v / 16 / (1 << height_log2) * st)) << 32))
            else: c.reg(gp.UV, u | ((v & 0x3FFF) << 16))
            gp.vertex(c, vx * 16, vy * 16)
    c.read(gp.FRAME_PAGE, gp.PSMCT32); return c.bytes()
def console(blob):
    kept = sg.KEEP / ("rows-" + hashlib.sha1(blob).hexdigest()[:16] + ".bin")
    if not kept.exists():
        gp.build_probe(); (gp.WORK / "probe.cmd").write_bytes(blob); (gp.WORK / "probe.out").unlink(missing_ok=True)
        subprocess.run([gp.ROOT / "scripts/ps2link", "--reset", "--host", "192.168.1.251", "--root", gp.WORK, "--marker", "gs_probe finished", "--timeout", "60", "gs_probe.elf"], capture_output=True, text=True)
        kept.write_bytes((gp.WORK / "probe.out").read_bytes())
    return kept.read_bytes()
for height_log2, st, u in ((1, None, 24), (2, None, 24), (1, 1.0, 24), (1, 1.5, 24), (2, 1.5, 24), (1, None, 511 * 16 + 8), (1, None, 513 * 16 + 8), (1, None, 801 * 16 + 8), (1, 1.5, 801 * 16 + 8), (2, None, 801 * 16 + 8)):
    for bilinear in (True, False):
        blob = commands(height_log2, bilinear, st, u)
        reds = []
        for raw in (console(blob), gp.run_in_emulator(blob, "rows")):
            px = struct.unpack(f"<{gp.WIDTH * gp.HEIGHT}I", raw); reds.append([px[i * 8 + 1] & 255 for i in range(len(VS))])
        print("1024 by %d, %s, %s:" % (1 << height_log2, "bilinear" if bilinear else "nearest", "S, T and a Q of %s" % st if st else "U and V"), "at U of", u / 16)
        print("   V/16   ", " ".join("%4d" % v for v in VS)); print("   console", " ".join("%4d" % r for r in reds[0])); print("   emulator", " ".join("%3d" % r for r in reds[1]))
