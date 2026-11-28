"""What AA1 does at a line's ends: a frame of 512 flat white AA1 lines without ABE over a frame
cleared to nothing, each alone in a 16x16 cell, a few pixels long with ends at any sixteenths.
Without ABE an AA1 pixel's alpha is written as its coverage, so the frame's alpha is each
pixel's coverage. ask(lines) -> for each ((x0, y0), (x1, y1)), in sixteenths within its cell,
a 16x16 list of rows of coverage. Usage: aa_ends.py"""
import sys, random, hashlib, struct, subprocess, time, importlib, collections
sys.path.insert(0, "experiments/models")
from gs_ask import gp, KEEP
def make(count=512, seed="aa ends", kind="any"):
    rng = random.Random(seed); out = []
    for i in range(count):
        if kind == "level":      # Exactly along x, at a row's centre or off it
            y = rng.randrange(64, 192); x0 = rng.randrange(48, 112); out.append(((x0, y), (x0 + rng.randrange(40, 100), y)))
        else:
            a = (rng.randrange(40, 216), rng.randrange(40, 216)); b = (rng.randrange(40, 216), rng.randrange(40, 216)); out.append((a, b))
    return out
def commands_for(lines):
    c = gp.Commands(); gp.setup(c); gp.clear(c)
    for i, (a, b) in enumerate(lines):
        cx, cy = (i % 32) * 16, (i // 32) * 16
        gp.scissor(c, cx, cy, cx + 15, cy + 15); c.reg(gp.PRIM, gp.LINE | gp.AA1); gp.color(c, 0xFF, 0xFF, 0xFF, 0x80)
        for x, y in (a, b): gp.vertex(c, cx * 16 + x, cy * 16 + y)
    c.read(gp.FRAME_PAGE, gp.PSMCT32); return c.bytes()
def ask(lines, emulator=False):
    blob = commands_for(lines); kept = KEEP / ("aaends-" + hashlib.sha1(blob).hexdigest()[:16] + ".bin")
    if emulator: raw = gp.run_in_emulator(blob, "aaends")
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
    return [[[px[((i // 32) * 16 + y) * gp.WIDTH + (i % 32) * 16 + x] >> 24 for x in range(16)] for y in range(16)] for i in range(len(lines))]
def show(line, con, emu):
    (x0, y0), (x1, y1) = line
    print("line from %.4f,%.4f to %.4f,%.4f (console, / emulator where it differs)" % (x0 / 16, y0 / 16, x1 / 16, y1 / 16))
    for y in range(16):
        if any(con[y]) or any(emu[y]): print("   y%2d " % y + " ".join(("%3d    " % c if c == e else "%3d/%-3d" % (c, e)) if c or e else "  .    " for c, e in zip(con[y], emu[y])))
if __name__ == "__main__":
    for kind in ("any", "level"):
        lines = make(kind=kind); con, emu = ask(lines), ask(lines, True)
        wrong = [i for i in range(len(lines)) if con[i] != emu[i]]
        sizes = collections.Counter(abs(c - e) > 8 for i in wrong for rc, re in zip(con[i], emu[i]) for c, e in zip(rc, re) if c != e)
        print("%s lines: the emulator has %d of %d wholly right; pixels differing by more than 8: %d, by less: %d" % (kind, len(lines) - len(wrong), len(lines), sizes[True], sizes[False]))
        for i in wrong[:4]: show(lines[i], con[i], emu[i])
