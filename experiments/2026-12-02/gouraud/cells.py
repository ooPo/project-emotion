"""Which cells of a gs-probe suite the emulator draws differently from the console, with each
cell's label where the suite has them (game-primitives, game-tests...) and a few of the pixels:
where to look when a suite of many kinds of primitive is a few pixels off.
usage: cells.py <suite> [labels list name in gs-probe, as GAME_PRIMITIVES] [--vulkan]"""
import gzip, importlib.machinery, importlib.util, struct, sys, collections
sys.dont_write_bytecode = True
_l = importlib.machinery.SourceFileLoader("gp", "scripts/gs-probe"); _s = importlib.util.spec_from_loader("gp", _l)
gp = importlib.util.module_from_spec(_s); _l.exec_module(gp)
name = sys.argv[1]
labels = getattr(gp, sys.argv[2]) if len(sys.argv) > 2 and not sys.argv[2].startswith("--") else None
if "--vulkan" in sys.argv: gp.REPLAY_FLAGS[:] = ["--gpu"]
commands = gzip.decompress((gp.RESULTS / f"{name}.cmd.gz").read_bytes())
hardware = gzip.decompress((gp.RESULTS / f"{name}.out.gz").read_bytes())
ours = gp.run_in_emulator(commands, f"cells-{name}")
count = gp.WIDTH * gp.HEIGHT
a = struct.unpack(f"<{count}I", hardware[:count * 4]); b = struct.unpack(f"<{count}I", ours[:count * 4])
cells = collections.defaultdict(list)
for i in range(count):
    if a[i] != b[i]:
        x, y = i % gp.WIDTH, i // gp.WIDTH
        cells[(y // gp.CELL) * gp.COLUMNS + x // gp.CELL].append((x, y, a[i], b[i]))
for index in sorted(cells):
    pixels = cells[index]
    label = labels[index % len(labels)] if labels else ""
    print(f"cell {index:3} ({index % gp.COLUMNS * gp.CELL},{index // gp.COLUMNS * gp.CELL}) {len(pixels):4} pixels  {label}")
    for x, y, ps2, here in pixels[:4]:
        print(f"      ({x},{y}) PS2 {ps2:08X} here {here:08X}")
print(sum(len(p) for p in cells.values()), "pixels in", len(cells), "cells")
