import pickle
data = pickle.load(open("build/zfit.pkl","rb"))
def cutm(x, m, mode):
    if m is None: return x
    s = max(0, x.bit_length() - m)
    if s == 0: return x
    if mode == "t": return (x >> s) << s
    return ((x + (1 << (s-1))) >> s) << s
pre = []
for v, short in data:
    v0, v1, v2 = v
    det = (v1[0]-v0[0])*(v2[1]-v0[1]) - (v2[0]-v0[0])*(v1[1]-v0[1])
    nx = 16*((v1[2]-v0[2])*(v2[1]-v0[1]) - (v2[2]-v0[2])*(v1[1]-v0[1]))
    assert abs(nx) * 32 == abs(det)
    pre.append((abs(nx), abs(det), short))
best = []
opts = [(None, "t")] + [(m, md) for m in range(6, 27) for md in "tr"]
for M, mm in opts:
    ns = [cutm(nx, M, mm) for nx, _, _ in pre]
    for K, km in opts:
        ds = [cutm(det, K, km) for _, det, _ in pre]
        for N in range(10, 44):
            for nm in "tr":
                ok = 0
                for n_, d_, (_, _, short) in zip(ns, ds, pre):
                    S = N - 1 + d_.bit_length()
                    r = (1 << S) // d_ if nm == "t" else (2*(1 << S)//d_ + 1)//2
                    ok += (n_ * r * 32 < (1 << S)) == short
                best.append((ok, M, mm, K, km, N, nm))
best.sort(key=lambda r: -r[0]); print(best[:12])
