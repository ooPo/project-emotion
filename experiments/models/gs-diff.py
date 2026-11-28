"""Where a gs-probe suite's pixels differ between the emulator and the console's kept answers:
by 32 x 32 cell, by how far each channel is off, and the worst cells' places, to choose what to
probe next. usage: gs-diff.py <suite> ..."""
import sys, gzip, struct, collections, importlib.machinery, importlib.util
sys.dont_write_bytecode = True
l = importlib.machinery.SourceFileLoader("gp", "scripts/gs-probe"); s = importlib.util.spec_from_loader("gp", l)
gp = importlib.util.module_from_spec(s); l.exec_module(gp)
def study(name):
    commands = gzip.decompress((gp.RESULTS / f"{name}.cmd.gz").read_bytes())
    ps2 = gzip.decompress((gp.RESULTS / f"{name}.out.gz").read_bytes())
    emu = gp.run_in_emulator(commands, "diff-" + name)
    n = min(len(ps2), len(emu)) // 4
    a = struct.unpack(f"<{n}I", ps2[:n * 4]); b = struct.unpack(f"<{n}I", emu[:n * 4])
    cells = collections.Counter(); off = collections.Counter(); total = 0
    for i in range(n):
        if a[i] != b[i]:
            total += 1
            frame, at = divmod(i, gp.WIDTH * gp.HEIGHT); y, x = divmod(at, gp.WIDTH)
            cells[(frame, x // 32, y // 32)] += 1
            worst = max(abs(((a[i] >> s) & 255) - ((b[i] >> s) & 255)) for s in (0, 8, 16, 24))
            off[min(worst, 9)] += 1
    print("%s: %d pixels differ, in %d cells of %d; by the largest channel difference: %s" % (name, total, len(cells), n // 1024, dict(sorted(off.items()))))
    print("   worst cells (frame, column, row: pixels):", ", ".join("%d,%d,%d: %d" % (k + (v,)) for k, v in cells.most_common(10)))
    return cells
if __name__ == "__main__":
    for name in sys.argv[1:]: study(name)
