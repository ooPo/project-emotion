import importlib.machinery, importlib.util, sys, re, itertools
from fractions import Fraction
sys.dont_write_bytecode = True
l = importlib.machinery.SourceFileLoader("gd", "scripts/gs-depth"); s = importlib.util.spec_from_loader("gd", l)
d = importlib.util.module_from_spec(s); l.exec_module(d)
c = d.colour
data = []
labels = {}
for line in open("experiments/models/zsweep.txt"):
    f = line.split(); labels[(f[0], int(f[1]))] = f[2] == "SHORT"
for b, sh in enumerate([True, False, True, False, True, True, True, True]):
    labels[("z-bottom-left-ramps", b)] = sh
cache = {}
for (suite, i), sh in labels.items():
    if suite not in cache: cache[suite] = c.triangles(c.load(suite)[0])
    v = cache[suite][i][0]
    data.append(([(p[0], p[1], p[2][0]) for p in v], sh))
import pickle; pickle.dump(data, open("build/zfit.pkl", "wb"))
print(len(data), data[0])
