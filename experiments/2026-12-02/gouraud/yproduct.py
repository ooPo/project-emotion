"""What the anchor's y product must be: with the x product cut to 10 bits, for each triangle,
channel and pair of rows, the range of amounts that added to the rule's value give the
console's in every pixel of the pair, beside the exact product's part below 1/1024.
Prints the pairs whose range excludes nothing added.
usage: yproduct.py <suite> [how many]"""
import importlib.machinery, importlib.util, sys, collections
from fractions import Fraction
from math import floor
sys.dont_write_bytecode = True
sys.argv_keep = sys.argv; sys.argv = sys.argv[:1]
_l = importlib.machinery.SourceFileLoader("an", "experiments/2026-12-02/gouraud/anchor.py"); _s = importlib.util.spec_from_loader("an", _l)
an = importlib.util.module_from_spec(_s)
import io, contextlib
gi = None
# anchor.py runs its scoring on import; give it no suites to score
import builtins
src = open("experiments/2026-12-02/gouraud/anchor.py").read().split("VARIANTS = ")[0]
ns = {}; exec(compile(src, "anchor", "exec"), ns); gi = ns["gi"]; rule = ns["rule"]
name = sys.argv_keep[1]; most = int(sys.argv_keep[2]) if len(sys.argv_keep) > 2 else 30
commands, answers = gi.load(name); final = {}
for v, sc in gi.triangles(commands):
    for y, xs in gi.covered(v, sc).items():
        for x in xs: final[(x, y)] = v
ranges = {}
rules = {}
for (x, y), v in final.items():
    if gi.middle_on_left(v): continue
    for ch in range(3):
        k = (id(v), ch)
        if k not in rules: rules[k] = rule(v, ch, False, "x", 10)
        value = rules[k](x, y); theirs = (answers[y * gi.WIDTH + x] >> (8 * ch)) & 0xFF
        if theirs in (0, 255): continue
        lo, hi = theirs - value, theirs + 1 - value   # lo <= e < hi
        key = (id(v), ch, y // 2)
        r = ranges.setdefault(key, [Fraction(-10), Fraction(10), v])
        r[0] = max(r[0], lo); r[1] = min(r[1], hi)
shown = 0
for (vid, ch, pair), (lo, hi, v) in sorted(ranges.items(), key=lambda kv: (kv[0][2], kv[0][1])):
    if lo <= 0 < hi: continue
    gx, gy = gi.measured_gradients(v, ch); gyb = gi.toward_zero(gy, 10)
    top = min(v, key=lambda p: (p[1], p[0])); left = min(v, key=lambda p: (p[0], p[1]))
    row = pair * 2 + (0 if left is top else 1)
    dy = row - Fraction(left[1], 16); py = gyb * dy * 1024
    print(f"pair {pair} ch{ch} needs {float(lo*1024):+.3f} <= e < {float(hi*1024):+.3f} /1024; gy10 {int(gyb*1024):+d}/1024 dy {float(dy):+.4f} (frac16 {left[1]%16}) product {float(py):+.4f} left is top {left is top}")
    shown += 1
    if shown >= most: break
print(len([1 for lo, hi, v in ranges.values() if not lo <= 0 < hi]), "of", len(ranges), "pairs need something added")

# Which rounding of the product, to a whole 1/1024, every pair allows: pairs it breaks, by the
# product's sign and whether the leftmost vertex is the top one.
from math import ceil
ways = {"as it is": lambda p: p, "toward zero": lambda p: gi.toward_zero(p, 0), "floor": lambda p: floor(p), "ceil": lambda p: ceil(p),
        "away": lambda p: -gi.toward_zero(-p, 0) if p == floor(p) else (ceil(p) if p > 0 else floor(p))}
broken = {w: collections.Counter() for w in ways}
for (vid, ch, pair), (lo, hi, v) in ranges.items():
    gx, gy = gi.measured_gradients(v, ch); gyb = gi.toward_zero(gy, 10)
    top = min(v, key=lambda q: (q[1], q[0])); left = min(v, key=lambda q: (q[0], q[1]))
    row = pair * 2 + (0 if left is top else 1)
    py = gyb * (row - Fraction(left[1], 16)) * 1024
    for w, f in ways.items():
        e = (f(py) - py) / 1024
        if not lo <= e < hi: broken[w][("product", "+" if py > 0 else "-", "left is top", left is top)] += 1
for w in ways: print(f"{w:12} breaks {sum(broken[w].values()):5}", dict(broken[w]))

# The pairs that rounding the product up breaks, the same way: what they allow.
shown = 0
for (vid, ch, pair), (lo, hi, v) in sorted(ranges.items(), key=lambda kv: (kv[0][2], kv[0][1])):
    gx, gy = gi.measured_gradients(v, ch); gyb = gi.toward_zero(gy, 10)
    top = min(v, key=lambda q: (q[1], q[0])); left = min(v, key=lambda q: (q[0], q[1]))
    row = pair * 2 + (0 if left is top else 1)
    dy = row - Fraction(left[1], 16); py = gyb * dy * 1024; e = (ceil(py) - py) / 1024
    if lo <= e < hi or shown >= most: continue
    shown += 1
    print(f"up breaks: pair {pair} ch{ch} allows {float(lo*1024):+.3f} <= e < {float(hi*1024):+.3f}; gy10 {int(gyb*1024):+d} dy {float(dy):+.4f} (frac16 {left[1]%16}) product {float(py):+.4f} gx10 {int(gi.toward_zero(gx,10)*1024):+d} left is top {left is top}")

# Every pair that pins the product to within a 1/1024: what it allows, by the distance.
if "--tight" in sys.argv_keep:
    seen = set()
    for (vid, ch, pair), (lo, hi, v) in sorted(ranges.items(), key=lambda kv: (kv[0][2], kv[0][1])):
        if lo * 1024 <= -1 and hi * 1024 >= 1: continue
        gx, gy = gi.measured_gradients(v, ch); gyb = gi.toward_zero(gy, 10)
        top = min(v, key=lambda q: (q[1], q[0])); left = min(v, key=lambda q: (q[0], q[1]))
        row = pair * 2 + (0 if left is top else 1)
        dy = row - Fraction(left[1], 16); py = gyb * dy * 1024
        key = (int(gyb * 1024), dy)
        if key in seen: continue
        seen.add(key)
        print(f"tight: gy10 {int(gyb*1024):+4d} lefty {left[1]//16}+{left[1]%16:2d}/16 row {row} dy {float(dy):+9.4f} product {float(py):+10.4f} allows [{float(lo*1024):+.3f}, {float(hi*1024):+.3f}) gy {float(gy*1024):+.4f} top {left is top}")

# By whether the leftmost vertex's row is odd, whether it's the top vertex and the product's
# sign: how many pairs each rounding breaks.
if "--buckets" in sys.argv_keep:
    table = collections.defaultdict(collections.Counter)
    for (vid, ch, pair), (lo, hi, v) in ranges.items():
        gx, gy = gi.measured_gradients(v, ch); gyb = gi.toward_zero(gy, 10)
        top = min(v, key=lambda q: (q[1], q[0])); left = min(v, key=lambda q: (q[0], q[1]))
        row = pair * 2 + (0 if left is top else 1)
        py = gyb * (row - Fraction(left[1], 16)) * 1024
        if py == floor(py): continue
        key = ("odd" if (left[1] // 16) % 2 else "even", "top" if left is top else "not top", "+" if py > 0 else "-")
        table[key]["pairs"] += 1
        for w, f in (("as is", lambda q: q), ("floor", floor), ("ceil", ceil)):
            if not lo <= (f(py) - py) / 1024 < hi: table[key][w] += 1
    for key in sorted(table): print("bucket", *key, dict(table[key]))
