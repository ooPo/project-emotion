"""whole.py's rule, nothing fitted, on a set of long steep edges (steep.py's rows), with each
edge's window for a shift of its line inward (in 1/2^21 of a pixel; 1024 to a unit) and the
group starts that would meet it unshifted.  usage: score.py <name> [list]"""
import sys, pickle, collections
name = sys.argv[1]; show = len(sys.argv) > 2
sys.argv = [sys.argv[0], "tri"]
from whole import setup, cover, U
from whole6 import window
rows = pickle.load(open(f"build/aa1/{name}-rows.pkl", "rb")); left = "left" in name
kind, side, edges, _, _ = pickle.load(open(f"build/aa1/{name}.pkl", "rb"))
third = {(f, b): t for f, b, a_, b_, t in edges}
by = collections.OrderedDict()
for r in rows: by.setdefault((r[0], r[1]), []).append(r)
ok = n = 0; tab = collections.Counter()
for (frame, band), v in by.items():
    a, b = v[0][9], v[0][10]
    e = setup(a, b, -1 if left else 1, {}, None)
    pix = [(r[3], r[2], r[5], 0) for r in v]
    good = sum(cover(e, x, y) == p for x, y, p, _ in pix); ok += good; n += len(pix)
    lo, hi = window(e, pix)
    Gs = [(G - e["g"]) % 4 for G in range(4) if (lambda w: w[0] <= 256 and w[1] >= -256)(window(dict(e, g=G), pix))]
    t = third[(frame, band)]
    where = "third below" if t[1] > b[1] else "third above" if t[1] < a[1] else "third between"
    tab[(where, "outer on top" if (e["oM"] == a[1]) else "outer below", tuple(Gs))] += 1
    if show: print(f"f{frame} b{band} {where:13} s={e['s']:6} {good:3} of {len(pix)}  shift [{lo:6},{hi:6}]{' UNMET' if lo > hi else ''}  group starts that meet it, less the rule's: {Gs}")
print(name, ok, "of", n, f"({100 * ok / n:.1f}%)")
for k in sorted(tab): print("   ", k, tab[k])
