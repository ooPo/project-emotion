"""The primitives a gs-probe suite sends inside one cell: PRIM and each vertex's registers as
sent, with x and y in pixels and sixteenths, for looking at a cell cells.py points at.
usage: prims.py <suite> <cell x> <cell y>   (the cell's top left corner, in pixels)"""
import gzip, struct, sys, importlib.machinery, importlib.util
sys.dont_write_bytecode = True
_l = importlib.machinery.SourceFileLoader("gp", "scripts/gs-probe"); _s = importlib.util.spec_from_loader("gp", _l)
gp = importlib.util.module_from_spec(_s); _l.exec_module(gp)
name, cx, cy = sys.argv[1], int(sys.argv[2]), int(sys.argv[3])
commands = gzip.decompress((gp.RESULTS / f"{name}.cmd.gz").read_bytes())
words = struct.unpack(f"<{(len(commands) - 8) // 8}Q", commands[8:])
names = {0x00: "PRIM", 0x01: "RGBAQ", 0x02: "ST", 0x03: "UV", 0x04: "XYZF2", 0x05: "XYZ2", 0x0C: "XYZF3", 0x0D: "XYZ3",
         0x18: "XYOFFSET_1", 0x40: "SCISSOR_1", 0x47: "TEST_1", 0x42: "ALPHA_1", 0x1B: "PRMODE", 0x1A: "PRMODECONT"}
i = 0; pending = []; inside = False
while i < len(words) and words[i] != 0:
    if words[i] == 2: i += 5; continue
    r, v = words[i + 1], words[i + 2]; i += 3
    if r == 0x40:
        inside = (v & 0x7FF) == cx and ((v >> 32) & 0x7FF) == cy
        if inside: print(f"SCISSOR {v & 0x7FF}..{(v >> 16) & 0x7FF} x {(v >> 32) & 0x7FF}..{(v >> 48) & 0x7FF}")
        continue
    if not inside or r not in names: continue
    if names[r].startswith("XYZ"):
        x, y = v & 0xFFFF, (v >> 16) & 0xFFFF
        print(f"  {names[r]:6} x {x // 16}+{x % 16}/16 y {y // 16}+{y % 16}/16 z {v >> 32:#x}")
    else:
        print(f"  {names[r]:6} {v:#x}")
