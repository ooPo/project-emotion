"""What the vif-timing-3 loads say directly, with no model: for each VIF and each count of NOPs
before B, the window each of B's 24 vectors landed in, in cycles after the MSCAL was taken
less the program's start delay (a load at N + v saw it or didn't)."""
import sys
sys.path.insert(0, "experiments/2026-12-04/vif-joint")
import model as M
obs = M.fit1.observations("vif-timing-3", M.vp.vif_timing_3_suite)
for vif0 in (True, False):
    print("VIF0" if vif0 else "VIF1", " (vector: latest unseen load .. earliest seen load)")
    for nops in range(8):
        low, high = [-1] * 24, [999] * 24
        for label, v0, words, mscal, b, load_times, seen in obs:
            if v0 != vif0 or f" {nops} NOPs" not in label:
                continue
            for v, (lt, s) in enumerate(zip(load_times, seen)):
                if s is True:
                    high[v] = min(high[v], lt)
                elif s is False:
                    low[v] = max(low[v], lt)
        b_word = None
        print(f"  {nops} NOPs:", " ".join(f"{l:3}<{h:<3}" + ("!" if l >= h else "") for l, h in zip(low, high)))
