"""One 32 x 32 cell of a gs-probe suite, the console's against the emulator's: a map of which
pixels differ, a few of their values, and the registers the cell was drawn with.
usage: gs-cell.py <suite> <column> <row>"""
import sys, gzip, struct, importlib.machinery, importlib.util
sys.dont_write_bytecode = True
l = importlib.machinery.SourceFileLoader("gp", "scripts/gs-probe"); s = importlib.util.spec_from_loader("gp", l)
gp = importlib.util.module_from_spec(s); l.exec_module(gp)
name, cx, cy = sys.argv[1], int(sys.argv[2]), int(sys.argv[3])
commands = gzip.decompress((gp.RESULTS / f"{name}.cmd.gz").read_bytes())
ps2 = gzip.decompress((gp.RESULTS / f"{name}.out.gz").read_bytes()); emu = gp.run_in_emulator(commands, "cell")
n = 512 * 256; a = struct.unpack(f"<{n}I", ps2[:n * 4]); b = struct.unpack(f"<{n}I", emu[:n * 4])
words = struct.unpack(f"<{(len(commands) - 8) // 8}Q", commands[8:])
# the registers written between this cell's scissor and the next
NAMES = {0: "PRIM", 1: "RGBAQ", 2: "ST", 3: "UV", 4: "XYZF2", 5: "XYZ2", 0x1B: "PRMODE", 0x1A: "PRMODECONT", 0x40: "SCISSOR_1", 0x41: "SCISSOR_2", 0x42: "ALPHA_1", 0x43: "ALPHA_2", 0x3D: "FOGCOL", 0x47: "TEST_1"}
i = 0; inside = False; regs = []
want = cx * 32 | ((cx * 32 + 31) << 16) | ((cy * 32) << 32) | ((cy * 32 + 31) << 48)
while i < len(words) and words[i] != 0:
    if words[i] == 2: i += 5; continue
    r, v = words[i + 1], words[i + 2]; i += 3
    if r == 0x40: inside = v == want
    if inside: regs.append((NAMES.get(r, hex(r)), v))
for r, v in regs:
    if r in ("XYZF2", "XYZ2"): print("  %s x %.4f y %.4f z %d f %d" % (r, (v & 0xFFFF) / 16 - cx * 32, ((v >> 16) & 0xFFFF) / 16 - cy * 32, (v >> 32) & 0xFFFFFF, v >> 56))
    elif r == "PRIM": print("  PRIM kind %d iip %d tme %d fge %d abe %d aa1 %d fst %d ctxt %d fix %d" % (v & 7, v >> 3 & 1, v >> 4 & 1, v >> 5 & 1, v >> 6 & 1, v >> 7 & 1, v >> 8 & 1, v >> 9 & 1, v >> 10 & 1))
    else: print("  %s %#x" % (r, v))
print("map: . same, o off by a little, X off by a lot (any channel by more than 8)")
shown = []
for y in range(cy * 32, cy * 32 + 32):
    line = ""
    for x in range(cx * 32, cx * 32 + 32):
        p, e = a[y * 512 + x], b[y * 512 + x]
        if p == e: line += "."
        else:
            d = max(abs(((p >> s) & 255) - ((e >> s) & 255)) for s in (0, 8, 16, 24))
            line += "X" if d > 8 else "o"
            if d > 8 and len(shown) < 6: shown.append((x - cx * 32, y - cy * 32, p, e))
    print("  " + line)
for x, y, p, e in shown: print("  at %2d,%2d the console has %08x, the emulator %08x" % (x, y, p, e))
