"""What the GS does with an S / Q too far for it: sprites with one S and Q each, at chosen
numbers of texels of the 64-texel texture, positive and negative; bilinear over the checker,
which shows U's sixteenths and whether its texel is odd, and nearest over the texture whose red
is each texel's column, which shows the texel. Console beside emulator."""
import sys, importlib, hashlib, subprocess, struct
sys.path.insert(0, "experiments/models")
sg = importlib.import_module("stq_grid"); gp = sg.gp
TEXELS = [0.25, 1.75, 100.3, 1000.3, 2040.55, 2047.3, 2047.95, 2048.0, 2048.1, 2048.6, 2049.3, 2100.3, 3000.3, 4095.8, 4096.3, 10000.3, 100000.3, 1e7 + 0.3]
def commands(bilinear, v_too):
    c = gp.Commands(); gp.setup(c); gp.clear(c)
    gp.textured(c, gp.checker_texture() if bilinear else gp.coordinate_texture(), bilinear)
    gp.scissor(c, 0, 0, gp.WIDTH - 1, gp.HEIGHT - 1); c.reg(gp.PRIM, gp.SPRITE | gp.TEXTURED)
    for j, sign in enumerate((1, -1)):
        for i, texels in enumerate(TEXELS):
            s = sg.f32(sign * texels / 64); t = s if v_too else sg.f32(8.5 / 1024)
            for vx, vy in ((i * 8, j * 4), (i * 8 + 4, j * 4 + 2)):
                c.reg(gp.RGBAQ, 0x80808080 | (sg.bits(1.0) << 32)); c.reg(gp.ST, sg.bits(s) | (sg.bits(t) << 32)); gp.vertex(c, vx * 16, vy * 16)
    c.read(gp.FRAME_PAGE, gp.PSMCT32); return c.bytes()
def console(blob):
    kept = sg.KEEP / ("far-" + hashlib.sha1(blob).hexdigest()[:16] + ".bin")
    if not kept.exists():
        gp.build_probe(); (gp.WORK / "probe.cmd").write_bytes(blob); (gp.WORK / "probe.out").unlink(missing_ok=True)
        subprocess.run([gp.ROOT / "scripts/ps2link", "--reset", "--host", "192.168.1.251", "--root", gp.WORK, "--marker", "gs_probe finished", "--timeout", "60", "gs_probe.elf"], capture_output=True, text=True)
        kept.write_bytes((gp.WORK / "probe.out").read_bytes())
    return kept.read_bytes()
def decode(bilinear, p):
    red, green = p & 255, p >> 8 & 255
    if not bilinear: return "texel %2d,%2d" % (red, green)
    # Red is 255 w / 16 toward an odd texel: the (odd, sixteenths) of U - 8 that give it
    fits = [("odd" if odd else "even") + " +%d/16" % w for odd in (0, 1) for w in range(16) if ((255 * (16 - w) if odd else 255 * w) * 16) >> 8 == red]
    return "red %3d: %s" % (red, " or ".join(fits))
if __name__ == "__main__":
    for bilinear, v_too in ((True, False), (False, False), (False, True)):
        blob = commands(bilinear, v_too); raws = (console(blob), gp.run_in_emulator(blob, "far"))
        print("bilinear over the checker" if bilinear else "nearest over the texels' own columns" + (", T as S" if v_too else ""))
        for j, sign in enumerate((1, -1)):
            for i, texels in enumerate(TEXELS):
                a, b = [decode(bilinear, struct.unpack_from("<I", raw, (j * 4 * gp.WIDTH + i * 8 + 1) * 4)[0]) for raw in raws]
                print("   %12.2f texels: %-34s %s" % (sign * texels, a, "" if a == b else "emulator: " + b))
