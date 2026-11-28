"""The level of detail against K: since it depends on Q only through 128 buckets of its
mantissa (lod_grid.py), a frame's 128 rows of sprites can each have a K and an L of their own,
with one sprite a bucket. ask(settings, exponent=0) -> for each (l, k), the 128 levels of detail
drawn, in sixteenths. Usage: lod_k.py"""
import sys, struct, hashlib, subprocess, time, importlib, pickle
sys.path.insert(0, "experiments/models")
lg = importlib.import_module("lod_grid"); gp = lg.gp
def commands_for(settings, exponent, mmin):
    c = gp.Commands(); gp.setup(c); gp.clear(c); gp.marked_levels(c); c.reg(gp.CLAMP_1, 0)
    gp.scissor(c, 0, 0, gp.WIDTH - 1, gp.HEIGHT - 1)
    for row, (l, k) in enumerate(settings):
        c.reg(gp.TEX1_1, (6 << 2) | (mmin << 6) | (l << 19) | ((k & 0xFFF) << 32)); c.reg(gp.PRIM, gp.SPRITE | gp.TEXTURED)
        for i in range(128):
            q = lg.f32((1 + (i + 0.5) / 128) * 2.0 ** exponent); st = lg.bits(lg.f32(0.0078125 * q)); x, y = i * 4, row * 2
            for vx, vy in ((x, y), (x + 4, y + 2)):
                c.reg(gp.RGBAQ, 0x80808080 | (lg.bits(q) << 32)); c.reg(gp.ST, st | (st << 32)); gp.vertex(c, vx * 16, vy * 16)
    c.read(gp.FRAME_PAGE, gp.PSMCT32); return c.bytes()
def ask(settings, exponent=0, emulator=False, mmin=3):
    assert len(settings) <= 128
    blob = commands_for(settings, exponent, mmin); kept = lg.KEEP / ("lodk-" + hashlib.sha1(blob).hexdigest()[:16] + ".bin")
    if emulator: raw = gp.run_in_emulator(blob, "lodk")
    else:
        if not kept.exists():
            gp.build_probe()
            for attempt in range(4):
                (gp.WORK / "probe.cmd").write_bytes(blob); (gp.WORK / "probe.out").unlink(missing_ok=True)
                subprocess.run([gp.ROOT / "scripts/ps2link", "--reset", "--host", "192.168.1.251", "--root", gp.WORK, "--marker", "gs_probe finished", "--timeout", "120", "gs_probe.elf"], capture_output=True, text=True)
                f = gp.WORK / "probe.out"
                if f.exists() and f.stat().st_size == gp.WIDTH * gp.HEIGHT * 4: break
                time.sleep(3)
            kept.write_bytes((gp.WORK / "probe.out").read_bytes()); time.sleep(5)
        raw = kept.read_bytes()
    px = struct.unpack(f"<{gp.WIDTH * gp.HEIGHT}I", raw)
    return [[lg.BLUES.get(px[row * 2 * gp.WIDTH + i * 4 + 1] >> 16 & 255) for i in range(128)] for row in range(len(settings))]
FRAMES = [[(0, k) for k in range(17, 81)] + [(1, k) for k in range(33, 97)], [(2, k) for k in range(65, 129)] + [(3, k) for k in range(97, 161)]]
if __name__ == "__main__":
    steps = {}
    for settings in FRAMES:
        for (l, k), row in zip(settings, ask(settings)):
            for i, v in enumerate(row):
                if v is not None and 0 < v < 96: steps.setdefault((l, i), {}).setdefault(k - v, []).append(k)
    pickle.dump(steps, open("build/gs-ask/lod-k.pkl", "wb"))
    for l in range(4):
        varying = [i for i in range(128) if len(steps.get((l, i), {})) > 1]
        print("L %d: %d of 128 buckets take more than one step off K as K varies" % (l, len(varying)))
        for i in varying[:6]: print("   bucket %3d:" % i, {g: "K %s" % ",".join(map(str, ks)) if len(ks) < 12 else "%d Ks, K mod 8 in %s" % (len(ks), sorted({k % 8 for k in ks})) for g, ks in sorted(steps[l, i].items())})
