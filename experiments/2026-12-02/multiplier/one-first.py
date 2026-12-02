"""1.0 * x on the console by which of x's Booth digits are negative: with 1.0 first the rows
have nothing below column 12 but the negative ones' 1s, so a result a step low says a 1 was
lost. Printed: for each set of negative digits among 0 to 7, how many came out low and not.
usage: one-first.py   (reads build/efu/fpu-mul-1.pkl and the kept fpu-arithmetic answers)"""
import collections, importlib.util, pickle
spec = importlib.util.spec_from_file_location("booth", "experiments/models/fpu-mul-booth.py")
booth = importlib.util.module_from_spec(spec); spec.loader.exec_module(booth)
pairs, results = pickle.load(open("build/efu/fpu-mul-1.pkl", "rb"))
seen = collections.defaultdict(lambda: [0, 0])
for (a, b), r in list(zip(pairs, results))[:3000]:
    d = booth.digits((b & 0x7FFFFF) | 0x800000)
    key = tuple(i for i in range(13) if d[i] < 0 and i <= 7)
    seen[key][r != booth.exact(a, b)] += 1
odd = [(k, v) for k, v in seen.items() if v[0] and v[1]]
print("sets of negative digits seen both ways:", odd)
by = collections.defaultdict(lambda: [0, 0])
for k, v in seen.items():
    low = set(i for i in k if i < 6)
    by[(len(low), 5 in k, 6 in k, 7 in k)][0] += v[0]; by[(len(low), 5 in k, 6 in k, 7 in k)][1] += v[1]
for k in sorted(by): print("negative below 6: %d, digit 5 %d, digit 6 %d, digit 7 %d: exact %d, low %d" % (*k, *by[k]))
