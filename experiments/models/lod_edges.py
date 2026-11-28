"""Where a triangle's level of detail takes its Q at the triangle's edges. Each triangle's Q
rises by exactly 1/128 of its mantissa a pixel, across (or, turned, down), from vertices on
whole pixels with a doubled area that's a power of two, so that the GS's plane for Q is exact;
over the marked levels with MMIN of 3 and L of 3 each pixel's blue is its level of detail, and
that names the 1/128 its Q was in: the x (or y) Q was taken at. Prints, for each pixel drawn,
that x less the pixel's own. triangles are (x0, y0, cx, flat_bottom, down): 64 pixels along the
flat edge and 16 the other way, the third vertex cx pixels along.
Usage: lod_edges.py [down]"""
import sys, hashlib, struct, subprocess, time, importlib, pickle
sys.path.insert(0, "experiments/models")
lg = importlib.import_module("lod_grid"); gp = lg.gp
STEPS = [v >> 24 for v in pickle.load(open("build/gs-ask/lod-packed.pkl", "rb"))]
K = 100
def make(down):
    out = []
    for i in range(32 if not down else 28):
        cx = [0, 3, 8, 13, 21, 30, 40, 64, 5, 17, 33, 50, 61, 26, 45, 11][i % 16]; flat_bottom = (i // 16) & 1
        if down: out.append((8 + (i % 14) * 36 + (i % 4), 8 + (i // 14) * 80 + (i % 3), cx, flat_bottom, True))
        else: out.append((4 + (i % 4) * 126 + (i % 5), 4 + (i // 4) * 30 + (i % 2), cx, flat_bottom, False))
    return out
def corners(t):
    """(x, y, along) in pixels for the three vertices: along is how far Q has risen."""
    x0, y0, cx, flat_bottom, down = t
    pts = [(0, 0), (64, 0), (cx, 16)] if not flat_bottom else [(0, 16), (64, 16), (cx, 0)]
    return [((x0 + b, y0 + a, a) if down else (x0 + a, y0 + b, a)) for a, b in pts]
def commands_for(ts):
    c = gp.Commands(); gp.setup(c); gp.clear(c); gp.marked_levels(c); c.reg(gp.CLAMP_1, 0)
    gp.scissor(c, 0, 0, gp.WIDTH - 1, gp.HEIGHT - 1); c.reg(gp.TEX1_1, (6 << 2) | (3 << 6) | (3 << 19) | (K << 32))
    for t in ts:
        c.reg(gp.PRIM, gp.TRIANGLE | gp.TEXTURED)
        for x, y, along in corners(t):
            q = lg.f32((16384 + 128 * along + 64) / 16384)          # Mid-way through its 1/128
            st = lg.bits(lg.f32(0.0078125 * q)); c.reg(gp.RGBAQ, 0x80808080 | (lg.bits(q) << 32)); c.reg(gp.ST, st | (st << 32)); gp.vertex(c, x * 16, y * 16)
    c.read(gp.FRAME_PAGE, gp.PSMCT32); return c.bytes()
def ask(ts, emulator=False):
    blob = commands_for(ts); kept = lg.KEEP / ("lodedges-" + hashlib.sha1(blob).hexdigest()[:16] + ".bin")
    if emulator: raw = gp.run_in_emulator(blob, "lodedges")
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
    return struct.unpack(f"<{gp.WIDTH * gp.HEIGHT}I", raw)
ALONG = {}
for b in range(128): ALONG.setdefault(K - STEPS[b], []).append(b)      # Level of detail -> the 1/128s that give it
def taken_at(px, x, y):
    """How far along Q was taken for pixel (x, y): the candidates, or None where nothing's drawn."""
    p = px[y * gp.WIDTH + x]
    if not p >> 24: return None
    return ALONG.get(lg.BLUES.get(p >> 16 & 255), [])
def show(t, con, emu):
    x0, y0, cx, flat_bottom, down = t
    print("triangle at %d,%d, third vertex %d along, flat edge at the %s%s" % (x0, y0, cx, "end" if flat_bottom else "start", ", turned" if down else ""))
    for b in range(0, 17):
        row = ""
        for a in range(-1, 66):
            x, y = (x0 + b, y0 + a) if down else (x0 + a, y0 + b)
            c, e = taken_at(con, x, y), taken_at(emu, x, y)
            if c is None: row += " ."; continue
            near = min(c, key=lambda v: abs(v - a)) - a if c else None
            mark = "?" if near is None else "0123456789"[near] if 0 <= near <= 9 else "abcdefghi"[-near - 1] if -9 <= near < 0 else "#"
            row += (" " if c == e else "!") + mark
        print("  %s %2d (%s %3d) %s" % ("x" if down else "y", b, "column" if down else "row", (x0 + b) if down else (y0 + b), row))
if __name__ == "__main__":
    down = len(sys.argv) > 1
    ts = make(down); con, emu = ask(ts), ask(ts, True)
    print("each pixel: where Q was taken, less the pixel's own place along (a to i are 1 to 9 before it); ! where the emulator differs")
    for t in ts[:6] + ts[16:19]: show(t, con, emu)
