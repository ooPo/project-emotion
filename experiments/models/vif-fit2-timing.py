"""Scores models of vif-fit2.py against the vif-timing suites' loads, as vif-fit.py does."""
import importlib.machinery, pathlib, sys
ROOT = pathlib.Path(__file__).resolve().parents[2]
f2 = importlib.machinery.SourceFileLoader("f2", str(ROOT / "experiments/models/vif-fit2.py")).load_module()
f1 = f2.fit1
m = f1.m
obs = (f1.observations("vif-timing", m.vif_timing_suite) +
       f1.observations("vif-timing-2", m.vif_timing_2_suite) +
       f1.observations("vif-timing-3", m.vif_timing_3_suite))

def score(p, vif0):
    subset = [o for o in obs if o[1] == vif0]
    sims = [f2.simulate(o[2], p, 8 if vif0 else 16) for o in subset]
    best = None
    for start in range(-10, 80):
        wrong = total = 0
        for (label, _, words, mscal, b, load_times, seen), (mscal_at, lands, _) in zip(subset, sims):
            if mscal_at is None:
                continue
            for v, (lt, sn) in enumerate(zip(load_times, seen)):
                if sn is None or v >= len(lands):
                    continue
                total += 1
                wrong += (lands[v] <= mscal_at + start + lt) != sn
        if best is None or wrong < best[0]:
            best = (wrong, total, start)
    return best

models = {
    "today": dict(rate=1, threshold=8, burst=8, latency=32, vector=1, first=32, offset=64, setup=0, mscal=0),
}
for setup in (0, 16, 32, 48, 56):
    for first in (4, 20):
        models[f"lat6 vec3 setup{setup} first{first}"] = dict(rate=1, threshold=8, burst=8, latency=6,
                                                             vector=3, first=first, offset=64, setup=setup, mscal=0)
for name, p in models.items():
    w, t, s = score(p, True)
    miss = f2.vpu_score(p, f2.vpu_observations(), 8)[0]
    print(f"{name:32} VIF0 loads: {w} of {t} wrong (start {s}); vpu-stat {miss} cycles outside")
    sys.stdout.flush()
