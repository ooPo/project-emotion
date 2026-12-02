"""Write the console's kept divisions (build/efu/div-*.pkl, from experiments/models) as text for
the C++ searches: one "n d m" a line, mantissas with their top bit, m the console's.
usage: dump.py  ->  build/divider/{random,below,tails,fixed,by15}.txt"""
import pickle, os
os.makedirs("build/divider", exist_ok=True)
M = lambda r: (r & 0x7FFFFF) | 0x800000
def out(name, rows):
    with open(f"build/divider/{name}.txt", "w") as f:
        for n, d, r in rows: f.write(f"{n} {d} {M(r)}\n")
    print(name, len(rows))
p, r = pickle.load(open("build/efu/div-random.pkl", "rb")); out("random", [(a[0], a[1], x) for a, x in zip(p, r)])
p, r = pickle.load(open("build/efu/div-below-one.pkl", "rb")); out("below", [(a[0], a[1], x) for a, x in zip(p, r)])
p, r = pickle.load(open("build/efu/div-tails2.pkl", "rb")); out("tails", [(a[0], a[1], x) for a, x in zip(p, r)])
p, r = pickle.load(open("build/efu/div-fixed-d2.pkl", "rb")); out("fixed", [(a[0], a[1], x) for a, x in zip(p, r)])
p, r = pickle.load(open("build/efu/div-by-1.5.pkl", "rb")); out("by15", [(n, 0xC00000, x) for n, x in zip(p, r)])
