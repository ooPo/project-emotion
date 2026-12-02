"""Whether the GS holds a Gouraud value to its vertices' smallest and largest, as the measured
rule had it: each suite scored with the rule's value held that way, held to 0..255 alone, and
by where the pixel is among the cases the two differ in.
usage: clamp.py [suite ...]"""
import collections, importlib.machinery, importlib.util, sys
from math import floor
sys.dont_write_bytecode = True
_l = importlib.machinery.SourceFileLoader("gi", "scripts/gs-interpolation"); _s = importlib.util.spec_from_loader("gi", _l)
gi = importlib.util.module_from_spec(_s); _l.exec_module(gi)
for name in sys.argv[1:] or gi.SUITES:
    commands, answers = gi.load(name)
    final = {}
    for v, scissor in gi.triangles(commands):
        for y, xs in gi.covered(v, scissor).items():
            for x in xs: final[(x, y)] = v
    built = {}; held = free = total = 0; where = collections.Counter()
    for (x, y), v in final.items():
        for ch in range(3):
            key = (id(v), ch)
            if key not in built: built[key] = gi.block_model(v, None, ch)
            low = min(p[2][ch] for p in v); high = max(p[2][ch] for p in v)
            value = built[key](x, y); theirs = (answers[y * gi.WIDTH + x] >> (8 * ch)) & 0xFF
            total += 1; held += max(low, min(high, value)) == theirs; free += max(0, min(255, value)) == theirs
            if not low <= value <= high:
                where[("outside by", min(3, max(low - value, value - high)), "console",
                       "held" if max(low, min(high, value)) == theirs else "free" if value == theirs else "other")] += 1
    print(f"{name:28} held {total - held:5} off, free {total - free:5} off, of {total}")
    for k, n in sorted(where.items()): print("     ", *k, n)
