"""Which texels bilinear filtering reads at the edges of a level past the first, as small-wrap.py
does for small textures: a 64-texel texture's levels 1 to 3, each in a 64x64 area of its own
whose every texel has 8 times its column in red and 8 times its row in green (blue past 32
either way), the level fixed by K, with REPEAT. A sprite mid-texel one way and on an edge the
other, at two fractions, gives the two rows or columns read: before the level's first texel
(coordinate 0), at its last (the level's size), and one whole texture further round each way.
Usage: mip-wrap.py"""
import sys, importlib, struct
sys.path.insert(0, "experiments/models")
sw = importlib.import_module("small-wrap"); sg = sw.sg; gp = sw.gp
LEVELS = [1, 2, 3]
EDGES = [("just before 0", 0), ("at the level's size", 1), ("a texture before 0", -1), ("a texture past the size", 2)]
def commands():
    c = gp.Commands(); gp.setup(c); gp.clear(c)
    bases = [gp.TEXTURE_PAGE * 32 + n * 64 for n in range(7)]
    def texel(u, v): return (u * 8 if u < 32 else 0) | ((v * 8 if v < 32 else 0) << 8) | ((0xFF if u >= 32 or v >= 32 else 0) << 16) | (0x80 << 24)
    for level in range(7): gp.upload(c, bases[level], 1, gp.PSMCT32, 64, 64, [texel(u, v) for v in range(64) for u in range(64)])
    c.reg(gp.TEX0_1, bases[0] | (1 << 14) | (gp.PSMCT32 << 20) | (6 << 26) | (6 << 30) | (1 << 34) | (1 << 35))
    c.reg(gp.MIPTBP1_1, bases[1] | (1 << 14) | (bases[2] << 20) | (1 << 34) | (bases[3] << 40) | (1 << 54))
    c.reg(gp.MIPTBP2_1, bases[4] | (1 << 14) | (bases[5] << 20) | (1 << 34) | (bases[6] << 40) | (1 << 54))
    c.reg(gp.CLAMP_1, 0); gp.scissor(c, 0, 0, gp.WIDTH - 1, gp.HEIGHT - 1)
    c.reg(gp.PRIM, gp.SPRITE | gp.TEXTURED); 
    row = 0
    for level in LEVELS:
        c.reg(gp.TEX1_1, 1 | (6 << 2) | (4 << 6) | ((level * 16) << 32))        # LCM: the level is K
        for name, turns in EDGES:
            for axis in (0, 1):
                for k, fraction in enumerate((0, 4)):
                    edge = (turns * 1024 + (fraction << level)) / 1024; mid = (8 << level) / 1024      # As S or T over a Q of 1
                    s, t = (mid, edge) if axis == 0 else (edge, mid)
                    x, y = (axis * 2 + k) * 8, row * 4
                    for vx, vy in ((x, y), (x + 4, y + 2)):
                        c.reg(gp.RGBAQ, 0x80808080 | (sg.bits(1.0) << 32)); c.reg(gp.ST, sg.bits(sg.f32(s)) | (sg.bits(sg.f32(t)) << 32)); gp.vertex(c, vx * 16, vy * 16)
            row += 1
    c.read(gp.FRAME_PAGE, gp.PSMCT32); return c.bytes()
def pair(raw, row, axis):
    px = [struct.unpack_from("<I", raw, ((row * 4) * gp.WIDTH + (axis * 2 + k) * 8 + 1) * 4)[0] for k in range(2)]
    if any(p >> 16 & 255 for p in px): return "past 32 (%06x %06x)" % tuple(p & 0xFFFFFF for p in px)
    a, b = [(p >> (8 if axis == 0 else 0)) & 255 for p in px]        # 4(r1 + r2) and 2 r1 + 6 r2
    second = round((b - a / 2) / 4); return "%d,%d" % (round(a / 4) - second, second)
if __name__ == "__main__":
    blob = commands(); con, emu = sw.console(blob), gp.run_in_emulator(blob, "mipwrap")
    row = 0
    for level in LEVELS:
        print("level %d, %d texels across (console, then the emulator where it differs)" % (level, 64 >> level))
        for name, turns in EDGES:
            cells = []
            for axis in (0, 1):
                a, b = pair(con, row, axis), pair(emu, row, axis); cells.append(("rows " if axis == 0 else "columns ") + (a if a == b else a + " / " + b))
            print("   %-24s %s" % (name, "   ".join(cells))); row += 1
