import importlib.machinery, importlib.util, pathlib, collections
spec = importlib.util.spec_from_file_location("fit", "experiments/models/vif-fit.py")
fit = importlib.util.module_from_spec(spec); spec.loader.exec_module(fit)
m = fit.m
obs = (fit.observations("vif-timing", m.vif_timing_suite) + fit.observations("vif-timing-2", m.vif_timing_2_suite) +
       fit.observations("vif-timing-3", m.vif_timing_3_suite))
p = dict(rate=2, threshold=8, latency=32, burst=8, mscal=0, mpg=0, first=32, start=3)
for vif0 in (True, False):
    margins = collections.Counter(); bad_tests = collections.Counter()
    for label, v0, words, mscal, b, load_times, seen in obs:
        if v0 != vif0: continue
        at, lands = fit.simulate(words, vif0, p)
        for v, (lt, s) in enumerate(zip(load_times, seen)):
            if s is None or v >= len(lands): continue
            margin = (at + p["start"] + lt) - lands[v]   # >= 0 predicts B
            if (margin >= 0) != s:
                margins[margin] += 1; bad_tests[label.split(" behind")[0]] += 1
    print("VIF0" if vif0 else "VIF1", "wrong by margin (cycles):", sorted(margins.items()))
    print("   ", bad_tests.most_common(8))
