"""Where the rule for a Gouraud line's colour (docs/hardware/gs-hardware.md, "Lines") misses a
console's values in gouraud-lines, whose lines run along the rows: each miss with the rule's
value before it's cut, the gradient, and where the pixel is in its block of 8. The lines are
made again from the suite's seed, as scripts/gs-probe's gouraud_lines makes them.
`drawn` starts the blocks from the first pixel the line draws.
usage: lines.py [across-cut: none|tz] [misses to list] [drawn]"""
import gzip, random, struct, sys, collections
from fractions import Fraction
from math import floor
WIDTH, HEIGHT = 512, 256
cut = sys.argv[1] if len(sys.argv) > 1 else "none"
answers = gzip.decompress(open("tests/hardware/results/gouraud-lines.out.gz", "rb").read())
answers = struct.unpack(f"<{len(answers) // 4}I", answers)
def tz(v, bits):
    s = 1 if v >= 0 else -1
    return s * Fraction(floor(abs(v) * 2**bits), 2**bits)
r = random.Random(30); kinds = collections.Counter(); misses = total = 0
for band in range(HEIGHT // 8):
    y = band * 8
    x0 = r.randrange(0, 64 * 16); x1 = r.randrange(x0 + 8 * 16, WIDTH * 16)
    ends = [(x0, y * 16 + r.randrange(8 * 16)), (x1, y * 16 + r.randrange(8 * 16))]
    if band % 2: ends.reverse()
    cols = [[r.randrange(256) for _ in range(4)] for _ in ends]
    (ax, ay), (bx, by) = ends
    if abs(bx - ax) < abs(by - ay): continue
    along = bx - ax; mirrored = along < 0; length = abs(along)
    start_x = 16 - ax if mirrored else ax
    start = (-(-start_x // 16)) // 2 * 2
    if "drawn" in sys.argv:      # From the first pixel the line draws: the one whose diamond it starts in
        px = (ax + 8) // 16; py = (ay + 8) // 16
        if abs(ax - px * 16) + abs(ay - py * 16) < 8:
            start = (1 - px if mirrored else px) // 2 * 2
    shift = 7 + length.bit_length(); recip = (1 << shift) // length
    for ch in range(3):
        scaled = Fraction(16 * (cols[1][ch] - cols[0][ch]) * recip, 1 << shift)
        block = tz(scaled, 10); pixel = tz(scaled, 4)
        across = block * (start + 2 - Fraction(start_x, 16))
        if cut == "tz": across = tz(across, 10)
        for py in range(y, y + 8):
            for px in range(WIDTH):
                word = answers[py * WIDTH + px]
                if word & 0xFFFFFF == 0: continue   # Not drawn (the clear is black)
                column = 1 - px if mirrored else px
                b, inside = divmod(column - start, 8)
                value = cols[0][ch] + across + 8 * b * block + (inside - 2) * pixel
                theirs = (word >> (8 * ch)) & 0xFF; total += 1
                if max(0, min(255, floor(value))) == theirs: continue
                misses += 1
                frac = float(value - floor(value))
                kinds[("off", theirs - floor(value))] += 1; kinds[("inside", inside)] += 1; kinds[("mirrored", mirrored)] += 1
                kinds[("fraction", "low" if frac < 0.02 else "high" if frac > 0.98 else "mid")] += 1
                kinds[("gradient sign", scaled > 0)] += 1
                if misses <= int(sys.argv[2]) if len(sys.argv) > 2 else misses <= 14:
                    print(f"  ({px},{py}) ch{ch} console {theirs} rule {float(value):.4f} block {float(block*1024):+.0f}/1024 pixel {float(pixel*16):+.0f}/16 inside {inside} blk {b} mirrored {mirrored} ends {ends} {cols[0][ch]}->{cols[1][ch]}")
print(misses, "of", total)
for k, n in sorted(kinds.items(), key=str): print("  ", k, n)
