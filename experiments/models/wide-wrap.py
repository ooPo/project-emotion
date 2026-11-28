"""What the GS reads for bilinear's second row when V wraps on a texture 1,024 texels wide:
the texture's rows are red on odd columns, and the rows of memory below it, which aren't the
texture's, are green (and blue from row 16), so a texel read from outside shows. Sprites at
several U, each mid-texel on a red column, and V. Usage: wide-wrap.py [height_log2]"""
import sys, importlib, hashlib, subprocess, struct
sys.path.insert(0, "experiments/models")
sg = importlib.import_module("stq_grid"); gp = sg.gp
US = [1, 65, 129, 257, 385, 511, 513, 577, 641, 705, 769, 801, 897, 1001, 1021]
VS = [-8, 0, 4, 8, 16, 24, 28, 32]
def commands(height_log2, width_log2=10):
    c = gp.Commands(); gp.setup(c); gp.clear(c); gp.textured(c, gp.checker_texture(), True)
    h = 1 << height_log2
    def texel(u, v): return (((0xFF if u & 1 else 0) if v < h else 0xFF00 if v < 16 else 0xFF0000) | (0x80 << 24))
    gp.upload(c, gp.TEXTURE_PAGE * 32, 16, gp.PSMCT32, 1024, 32, [texel(u, v) for v in range(32) for u in range(1024)])
    c.reg(gp.TEX0_1, (gp.TEXTURE_PAGE * 32) | (16 << 14) | (gp.PSMCT32 << 20) | (width_log2 << 26) | (height_log2 << 30) | (1 << 34) | (1 << 35))
    gp.scissor(c, 0, 0, gp.WIDTH - 1, gp.HEIGHT - 1)
    c.reg(gp.PRIM, gp.SPRITE | gp.TEXTURED | gp.USE_UV); gp.color(c, 0x80, 0x80, 0x80)
    for j, u in enumerate(US):
        for i, v in enumerate(VS):
            for vx, vy in ((i * 8, j * 4), (i * 8 + 4, j * 4 + 2)):
                c.reg(gp.UV, (u * 16 + 8) | ((v & 0x3FFF) << 16)); gp.vertex(c, vx * 16, vy * 16)
    c.read(gp.FRAME_PAGE, gp.PSMCT32); return c.bytes()
def console(blob):
    kept = sg.KEEP / ("wrap-" + hashlib.sha1(blob).hexdigest()[:16] + ".bin")
    if not kept.exists():
        gp.build_probe(); (gp.WORK / "probe.cmd").write_bytes(blob); (gp.WORK / "probe.out").unlink(missing_ok=True)
        subprocess.run([gp.ROOT / "scripts/ps2link", "--reset", "--host", "192.168.1.251", "--root", gp.WORK, "--marker", "gs_probe finished", "--timeout", "120", "gs_probe.elf"], capture_output=True, text=True)
        kept.write_bytes((gp.WORK / "probe.out").read_bytes())
    return kept.read_bytes()
if __name__ == "__main__":
    height_log2 = int(sys.argv[1]) if len(sys.argv) > 1 else 1
    width_log2 = int(sys.argv[2]) if len(sys.argv) > 2 else 10
    blob = commands(height_log2, width_log2); raws = (console(blob), gp.run_in_emulator(blob, "wrap"))
    print("1,024 by %d in memory, TEX0 says %d by %d; red,green,blue drawn, console then emulator where they differ" % (32, 1 << width_log2, 1 << height_log2))
    print("   U \\ V/16 " + "".join("%-26s" % v for v in VS))
    for j, u in enumerate(US):
        cells = []
        for i in range(len(VS)):
            both = []
            for raw in raws:
                p = struct.unpack_from("<I", raw, ((j * 4) * gp.WIDTH + i * 8 + 1) * 4)[0]; both.append("%d,%d,%d" % (p & 255, p >> 8 & 255, p >> 16 & 255))
            cells.append("%-26s" % (both[0] if both[0] == both[1] else both[0] + " / " + both[1]))
        print("   %6.1f   " % (u + 0.5) + "".join(cells))
