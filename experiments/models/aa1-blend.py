"""What AA1 without ABE writes inside a triangle, where coverage is 128: game-primitives' cells
with AA1 and no ABE, the console's pixel against the frame beneath (the same suite with nothing
drawn) and the source colour (the emulator's, which with coverage 128 is the source itself),
scored by 'the source', and by ALPHA's formula with each choice of its alpha."""
import sys, gzip, struct, collections, importlib.machinery, importlib.util
sys.dont_write_bytecode = True
l = importlib.machinery.SourceFileLoader("gp", "scripts/gs-probe"); s = importlib.util.spec_from_loader("gp", l)
gp = importlib.util.module_from_spec(s); l.exec_module(gp)
name, seed, labels = "game-primitives", 45, gp.GAME_PRIMITIVES
if len(sys.argv) > 1: name, seed = sys.argv[1], int(sys.argv[2])
commands = gzip.decompress((gp.RESULTS / f"{name}.cmd.gz").read_bytes())
ps2 = gzip.decompress((gp.RESULTS / f"{name}.out.gz").read_bytes()); emu = gp.run_in_emulator(commands, "aa1")
saved = gp.cells; gp.cells = lambda: []
under = gp.run_in_emulator(gp.game_primitives(seed).bytes(), "aa1-under")
gp.cells = saved
n = 512 * 256; a = struct.unpack(f"<{n}I", ps2[:n * 4]); b = struct.unpack(f"<{n}I", emu[:n * 4]); d = struct.unpack(f"<{n}I", under[:n * 4])
words = struct.unpack(f"<{(len(commands) - 8) // 8}Q", commands[8:])
alphas = {}; i = 0; cell = None
while i < len(words) and words[i] != 0:
    if words[i] == 2: i += 5; continue
    r, v = words[i + 1], words[i + 2]; i += 3
    if r == 0x40: cell = ((v & 0x7FF) // 32, ((v >> 32) & 0x7FF) // 32)
    if r == 0x42 and cell: alphas[cell] = v
ch = lambda p, k: (p >> (8 * k)) & 255
for index in range(128):
    label = labels[index % len(labels)]; cx, cy = index % 16, index // 16
    if "AA1" not in label or "ABE" in label or label.split()[0] in ("POINT", "SPRITE"): continue
    al = alphas[(cx, cy)]; A, B, C, D, FIX = al & 3, al >> 2 & 3, al >> 4 & 3, al >> 6 & 3, al >> 32 & 255
    score = collections.Counter(); total = 0
    for y in range(cy * 32, cy * 32 + 32):
        for x in range(cx * 32, cx * 32 + 32):
            p, e, u = a[y * 512 + x], b[y * 512 + x], d[y * 512 + x]
            if e >> 24 != 0x80 or e == u: continue          # the emulator's inside pixels only
            total += 1
            def formula(As, clamp=True):
                out = []
                for k in range(3):
                    pick = lambda sel: (ch(e, k), ch(u, k), 0)[sel]
                    v = ((pick(A) - pick(B)) * As >> 7) + pick(D)
                    out.append(max(0, min(255, v)) if clamp else v & 255)
                return tuple(out)
            got = tuple(ch(p, k) for k in range(3))
            score["the source"] += got == tuple(ch(e, k) for k in range(3))
            score["the frame beneath"] += got == tuple(ch(u, k) for k in range(3))
            score["ALPHA, with 128"] += got == formula(128)
            score["ALPHA, with its C"] += got == formula((128, ch(u, 3), FIX)[C])
            score["alpha written 80"] += p >> 24 == 0x80
    print("%2d,%d %-34s ALPHA %d %d %d %d FIX %02x: %4d inside; %s" % (cx, cy, label, A, B, C, D, FIX, total, dict(score)))
