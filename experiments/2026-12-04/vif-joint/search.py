"""A coordinate search of model2.py's numbers, one VIF at a time: VIF0 on its loads and
vpu-stat's ends, VIF1 on its loads and the pace marks.

    python3 experiments/2026-12-04/vif-joint/search.py
"""
import importlib.machinery, pathlib, sys

sys.dont_write_bytecode = True
HERE = pathlib.Path(__file__).resolve().parent
M2 = importlib.machinery.SourceFileLoader("model2", str(HERE / "model2.py")).load_module()

CHOICES = dict(rate=(1, 2, 3, 4), period=range(30, 56), after_room=range(20, 44),
               code=(1, 2), mpg=(0, 0.5, 1), data=(0, 0.5, 1), setup=(0, 1, 2), write=(1, 2, 3),
               fill=(1, 2, 3), start=[x / 2 for x in range(2, 14)], tie=(True, False), need=(4, 6, 8))


def cost(data, p, vif0):
    if vif0:
        return M2.score_loads(data, p, True)[0], M2.score_vpu(data, p)[0]
    return M2.score_loads(data, p, False)[0], M2.score_pace(data, p)[0]


def search(data, vif0):
    p = dict(M2.NEW)
    weight = (1, 1) if vif0 else (1, 3)
    best = cost(data, p, vif0)
    total = lambda c: c[0] * weight[0] + c[1] * weight[1]
    print("VIF0" if vif0 else "VIF1", "from", best)
    changed = True
    while changed:
        changed = False
        for key, values in CHOICES.items():
            for value in values:
                if value == p[key]:
                    continue
                c = cost(data, dict(p, **{key: value}), vif0)
                if total(c) < total(best):
                    best, p, changed = c, dict(p, **{key: value}), True
                    print(f"   {key} = {value}: {best}")
                    sys.stdout.flush()
    print("   ends at", best, {k: v for k, v in p.items() if M2.NEW[k] != v})
    return p


if __name__ == "__main__":
    data = M2.M.Data()
    search(data, True)
    search(data, False)
