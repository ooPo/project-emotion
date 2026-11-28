"""Filtering between mip levels when every texel differs: seven levels of random colours, and a
frame of 16,384 sprites 4 pixels by 2, each row with a minifying filter and a fixed level of
detail (LCM, K in sixteenths) of its own, and each sprite at a U and V of its own. Prints how
many sprites the emulator gives as the console does, by filter. Usage: trilinear-order.py"""
import sys, random, importlib, struct, collections
sys.path.insert(0, "experiments/models")
bo = importlib.import_module("bilinear-order"); sg = bo.sg; gp = bo.gp
def commands():
    rng = random.Random("trilinear order"); c = gp.Commands(); gp.setup(c); gp.clear(c)
    bases = [gp.TEXTURE_PAGE * 32 + n * 64 for n in range(7)]
    for level in range(7): gp.upload(c, bases[level], 1, gp.PSMCT32, 64, 64, [rng.randrange(1 << 24) | (0x80 << 24) for _ in range(4096)])
    c.reg(gp.TEX0_1, bases[0] | (1 << 14) | (gp.PSMCT32 << 20) | (6 << 26) | (6 << 30) | (1 << 34) | (1 << 35))
    c.reg(gp.MIPTBP1_1, bases[1] | (1 << 14) | (bases[2] << 20) | (1 << 34) | (bases[3] << 40) | (1 << 54))
    c.reg(gp.MIPTBP2_1, bases[4] | (1 << 14) | (bases[5] << 20) | (1 << 34) | (bases[6] << 40) | (1 << 54))
    c.reg(gp.CLAMP_1, 0); gp.scissor(c, 0, 0, gp.WIDTH - 1, gp.HEIGHT - 1); rows = []
    for row in range(128):
        mmin = [2, 3, 4, 5, 5, 3][row % 6]; k = rng.randrange(0, 97); rows.append((mmin, k))
        c.reg(gp.TEX1_1, 1 | (6 << 2) | (rng.randrange(2) << 5) | (mmin << 6) | (k << 32)); c.reg(gp.PRIM, gp.SPRITE | gp.TEXTURED | gp.USE_UV); gp.color(c, 0x80, 0x80, 0x80)
        for i in range(128):
            uv = rng.randrange(64 * 16) | (rng.randrange(64 * 16) << 16)
            for vx, vy in ((i * 4, row * 2), (i * 4 + 4, row * 2 + 2)): c.reg(gp.UV, uv); gp.vertex(c, vx * 16, vy * 16)
    c.read(gp.FRAME_PAGE, gp.PSMCT32); return c.bytes(), rows
if __name__ == "__main__":
    blob, rows = commands(); con = struct.unpack(f"<{gp.WIDTH * gp.HEIGHT}I", bo.console(blob)); emu = struct.unpack(f"<{gp.WIDTH * gp.HEIGHT}I", gp.run_in_emulator(blob, "trilinear"))
    by = collections.defaultdict(lambda: [0, 0]); worst = collections.Counter()
    for row, (mmin, k) in enumerate(rows):
        for i in range(128):
            a, b = con[row * 2 * gp.WIDTH + i * 4 + 1] & 0xFFFFFF, emu[row * 2 * gp.WIDTH + i * 4 + 1] & 0xFFFFFF
            key = "MMIN %d, %s" % (mmin, "on a level" if k % 16 == 0 else "between levels"); by[key][0] += a == b; by[key][1] += 1
            if a != b: worst[max(abs((a >> s & 255) - (b >> s & 255)) for s in (0, 8, 16))] += 1
    for key in sorted(by): print("%-28s the emulator matches %5d of %5d" % (key, *by[key]))
    print("sizes of the differences:", dict(sorted(worst.items())))
