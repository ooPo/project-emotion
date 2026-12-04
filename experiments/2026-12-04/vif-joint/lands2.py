"""As lands.py, for vif-timing-2: B's three vectors behind 0, 4, 8, 16 and 32 NOPs."""
import sys
sys.path.insert(0, "experiments/2026-12-04/vif-joint")
import model as M
obs = M.fit1.observations("vif-timing-2", M.vp.vif_timing_2_suite)
for vif0 in (True, False):
    print("VIF0" if vif0 else "VIF1")
    for nops in (0, 4, 8, 16, 32):
        low, high = [-1] * 3, [999] * 3
        where = None
        for label, v0, words, mscal, b, load_times, seen in obs:
            if v0 != vif0 or f": {nops} NOPs" not in label:
                continue
            where = (mscal, b)
            for v, (lt, s) in enumerate(zip(load_times, seen)):
                if s is True:
                    high[v] = min(high[v], lt)
                elif s is False:
                    low[v] = max(low[v], lt)
        print(f"  {nops:2} NOPs: MSCAL word {where[0]} (qw {where[0] // 4}), B's data words {where[1] + 1}..{where[1] + 9}:",
              " ".join(f"{l:3}<{h:<3}" for l, h in zip(low, high)))
