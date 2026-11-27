"""Joint search: models that fit vpu-stat's transfers well enough, scored on vif-timing's loads."""
import importlib.machinery, itertools, pathlib, sys, time
ROOT = pathlib.Path(__file__).resolve().parents[2]
t2 = importlib.machinery.SourceFileLoader("t2", str(ROOT / "experiments/models/vif-fit2-timing.py.mod")).load_module() if False else None
f2 = importlib.machinery.SourceFileLoader("f2", str(ROOT / "experiments/models/vif-fit2.py")).load_module()
src = (ROOT / "experiments/models/vif-fit2-timing.py").read_text().split("models = {")[0]
ns = {"__file__": str(ROOT / "experiments/models/vif-fit2-timing.py")}
exec(src, ns)
score = ns["score"]
vobs = f2.vpu_observations()
cands = []
for latency, threshold, burst, vector, setup, first in itertools.product(
        (6, 10, 14, 18, 22, 26, 32), (4, 8), (4, 8), (2, 3), (0, 16, 32, 48), (4, 20, 32)):
    p = dict(rate=1, threshold=threshold, burst=burst, latency=latency, vector=vector, first=first,
             offset=64, setup=setup, mscal=0)
    cands.append((f2.vpu_score(p, vobs, 8)[0], p))
cands.sort(key=lambda c: c[0])
print(len(cands), "candidates; scoring the 30 best on vpu-stat against vif-timing")
results = []
for vmiss, p in cands[:30]:
    w, t, s = score(p, True)
    results.append((w, vmiss, p, s))
    print(f"vpu-stat {vmiss:4} outside, loads {w:4} of {t} wrong  {p} start {s}")
    sys.stdout.flush()
