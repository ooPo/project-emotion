"""Which texels bilinear filtering reads at the edges of a small texture: memory holds texels
whose red is 16 times their column and green 16 times their row (blue past 16 either way), and
TEX0 names its top-left corner as a texture 1 to 16 texels wide and tall. A sprite mid-texel one
way and on an edge the other, at two fractions, gives the two rows (or columns) read. Repeat and
clamp. Prints, for each size, the pairs read at the top edge, bottom edge, left and right, on the
console and in the emulator. Usage: small-wrap.py"""
import sys, importlib, hashlib, subprocess, struct
sys.path.insert(0, "experiments/models")
sg = importlib.import_module("stq_grid"); gp = sg.gp
SIZES = [(w, h) for w in range(5) for h in range(5)]
def cases(w, h):
    """(u, v) in sixteenths, in pairs: each pair is one edge at fractions 8/8 and 4/12."""
    W, H = 16 << w, 16 << h; mu, mv = 8, 8          # Mid-texel on column 0, row 0
    return [(mu, 0), (mu, 4), (mu, H), (mu, H + 4), (0, mv), (4, mv), (W, mv), (W + 4, mv)]
def commands(clamp):
    c = gp.Commands(); gp.setup(c); gp.clear(c); gp.textured(c, gp.checker_texture(), True)
    def texel(u, v): return (u * 16 if u < 16 else 0) | ((v * 16 if v < 16 else 0) << 8) | ((0xFF if u >= 16 or v >= 16 else 0) << 16) | (0x80 << 24)
    gp.upload(c, gp.TEXTURE_PAGE * 32, 1, gp.PSMCT32, 64, 32, [texel(u, v) for v in range(32) for u in range(64)])
    c.reg(gp.CLAMP_1, 5 if clamp else 0)
    gp.scissor(c, 0, 0, gp.WIDTH - 1, gp.HEIGHT - 1)
    c.reg(gp.PRIM, gp.SPRITE | gp.TEXTURED | gp.USE_UV); gp.color(c, 0x80, 0x80, 0x80)
    for j, (w, h) in enumerate(SIZES):
        c.reg(gp.TEX0_1, (gp.TEXTURE_PAGE * 32) | (1 << 14) | (gp.PSMCT32 << 20) | (w << 26) | (h << 30) | (1 << 34) | (1 << 35))
        for i, (u, v) in enumerate(cases(w, h)):
            for vx, vy in ((i * 8, j * 4), (i * 8 + 4, j * 4 + 2)):
                c.reg(gp.UV, u | (v << 16)); gp.vertex(c, vx * 16, vy * 16)
    c.read(gp.FRAME_PAGE, gp.PSMCT32); return c.bytes()
def console(blob):
    kept = sg.KEEP / ("small-" + hashlib.sha1(blob).hexdigest()[:16] + ".bin")
    if not kept.exists():
        gp.build_probe(); (gp.WORK / "probe.cmd").write_bytes(blob); (gp.WORK / "probe.out").unlink(missing_ok=True)
        subprocess.run([gp.ROOT / "scripts/ps2link", "--reset", "--host", "192.168.1.251", "--root", gp.WORK, "--marker", "gs_probe finished", "--timeout", "120", "gs_probe.elf"], capture_output=True, text=True)
        kept.write_bytes((gp.WORK / "probe.out").read_bytes())
    return kept.read_bytes()
def pairs(raw, j):
    """The four edges' (first, second) rows or columns for size j, None where blue shows."""
    out = []
    for edge in range(4):
        px = [struct.unpack_from("<I", raw, ((j * 4) * gp.WIDTH + (edge * 2 + k) * 8 + 1) * 4)[0] for k in range(2)]
        if any(p >> 16 & 255 for p in px): out.append("past 16"); continue
        a, b = [(p >> (8 if edge < 2 else 0)) & 255 for p in px]     # 8(r1 + r2) and 4 r1 + 12 r2
        second = round((b - a / 2) / 8); first = round(a / 8) - second
        out.append("%d,%d" % (first, second))
    return out
if __name__ == "__main__":
    for clamp in (False, True):
        blob = commands(clamp); con, emu = console(blob), gp.run_in_emulator(blob, "small")
        print("CLAMP" if clamp else "REPEAT", "(console, then the emulator where it differs)")
        print("   size      rows at V of 0     rows at V of H     columns at U of 0  columns at U of W")
        for j, (w, h) in enumerate(SIZES):
            a, b = pairs(con, j), pairs(emu, j)
            print("   %2d by %-2d  " % (1 << w, 1 << h) + "".join("%-19s" % (x if x == y else x + " / " + y) for x, y in zip(a, b)))
