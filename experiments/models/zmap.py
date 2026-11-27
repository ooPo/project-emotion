import importlib.machinery, importlib.util, sys, struct, gzip, collections
sys.dont_write_bytecode = True
l = importlib.machinery.SourceFileLoader("gp", "scripts/gs-probe"); s = importlib.util.spec_from_loader("gp", l)
g = importlib.util.module_from_spec(s); l.exec_module(g)
def normal_map(z_page, z_psm, frame_psm=None, rows=64, cols=64):
    c = g.Commands(); g.setup(c, z_writes=True); g.clear(c)
    g.upload(c, 0, g.WIDTH // 64, g.PSMCT32, g.WIDTH, g.HEIGHT, [0] * (g.WIDTH * g.HEIGHT))
    c.reg(g.FRAME_1, 0 | (1 << 16) | ((frame_psm if frame_psm is not None else g.PSMCT32) << 24) | (0xFFFFFFFF << 32))
    c.reg(g.ZBUF_1, z_page | ((z_psm & 0xF) << 24)); c.reg(g.TEST_1, (1 << 16) | (1 << 17))
    g.scissor(c, 0, 0, 127, 127); c.reg(g.PRIM, g.POINT); g.color(c, 0x80, 0x80, 0x80)
    for y in range(rows):
        for x in range(cols):
            g.vertex(c, x * 16, y * 16, 0x1000000 | (y << 8) | x)
    c.read(0, g.PSMCT32)
    w = struct.unpack("<131072I", g.run_in_emulator(c.bytes())[:524288])
    return {i: ((v >> 8) & 0xFF, v & 0xFF) for i, v in enumerate(w) if v}
if __name__ == "__main__":
    normal = normal_map(16, g.PSMZ32)
    ans = struct.unpack("<131072I", gzip.decompress(open("tests/hardware/results/z-under-16-bit-frames-2.out.gz","rb").read())[:524288])
    rel = collections.defaultdict(collections.Counter)
    for i, a in enumerate(ans):
        if a and (a >> 24) == 0 and i in normal:  # the Z24 part, landing in the normal map
            y, x = (a >> 8) & 0xFF, a & 0xFF
            ny, nx = normal[i]
            rel[y // 16][(ny - y, nx - x)] += 1
    for band in sorted(rel): print(f"rows {band*16}-{band*16+15}: normal (y, x) - drawn (y, x):", rel[band].most_common(3))
