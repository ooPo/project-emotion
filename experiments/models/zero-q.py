"""S over a Q of zero, and over one too small to keep a bit beside S: sprites as in
far-coordinates.py, bilinear over the checker and nearest over the texels' own columns."""
import sys, importlib, struct
sys.path.insert(0, "experiments/models")
far = importlib.import_module("far-coordinates"); sg = far.sg; gp = far.gp
CASES = [(0.5, 0.0), (0.0, 0.0), (-0.5, 0.0), (0.5, -0.0), (1e-30, 0.0), (0.0, 1.0), (0.5, 1e-6), (-0.5, 1e-6), (0.5, 2.0 ** -15), (0.5, 2.0 ** -14), (0.5, 2.0 ** -13), (0.0078125, 2.0 ** -13), (0.5, 1e-30), (0.0, 1e-30), (1e-30, 1e-30), (2e-30, 1e-30)]
def commands(bilinear):
    c = gp.Commands(); gp.setup(c); gp.clear(c)
    gp.textured(c, gp.checker_texture() if bilinear else gp.coordinate_texture(), bilinear)
    gp.scissor(c, 0, 0, gp.WIDTH - 1, gp.HEIGHT - 1); c.reg(gp.PRIM, gp.SPRITE | gp.TEXTURED)
    for i, (s, q) in enumerate(CASES):
        for vx, vy in ((i * 8, 0), (i * 8 + 4, 2)):
            c.reg(gp.RGBAQ, 0x80808080 | (sg.bits(q) << 32)); c.reg(gp.ST, sg.bits(s) | (sg.bits(s) << 32)); gp.vertex(c, vx * 16, vy * 16)
    c.read(gp.FRAME_PAGE, gp.PSMCT32); return c.bytes()
for bilinear in (True, False):
    blob = commands(bilinear); raws = (far.console(blob), gp.run_in_emulator(blob, "zeroq"))
    print("bilinear" if bilinear else "nearest")
    for i, (s, q) in enumerate(CASES):
        a, b = [far.decode(bilinear, struct.unpack_from("<I", raw, (i * 8 + 1) * 4)[0]) for raw in raws]
        print("   S %-10g Q %-12g %-36s %s" % (s, q, a, "" if a == b else "emulator: " + b))
