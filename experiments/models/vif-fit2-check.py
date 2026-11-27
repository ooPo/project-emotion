import importlib.machinery, pathlib, sys
ROOT = pathlib.Path(__file__).resolve().parents[2]
f = importlib.machinery.SourceFileLoader("f2", str(ROOT / "experiments/models/vif-fit2.py")).load_module()
obs = f.vpu_observations()
models = {
    "today": dict(rate=1, threshold=8, burst=8, latency=32, vector=1, first=32, offset=64),
    "best": dict(rate=1, threshold=8, burst=8, latency=6, vector=3, first=60, offset=64),
    "today+vector3": dict(rate=1, threshold=8, burst=8, latency=32, vector=3, first=32, offset=64),
}
for name, p in models.items():
    miss, rows = f.vpu_score(p, obs, 8)
    print(f"{name}: {miss} cycles outside")
    for test, at, low, high in rows:
        mark = "" if low <= at <= high else f"  off by {min(abs(at-low), abs(at-high))}"
        print(f"   {test:10} predicted {at:5}  PS2 {low}..{high}{mark}")
