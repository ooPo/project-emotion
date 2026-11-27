import pickle, itertools
data = pickle.load(open("build/zfit.pkl", "rb"))
def tz(n, s):  # toward zero n / 2^s
    return n >> s if n >= 0 else -((-n) >> s)
def fl(n, s): return n >> s
results = []
for order in itertools.permutations(range(3)):
  for N in range(20, 48):
    for P in range(0, 40):          # bits dropped from each partial product
      for rnd in ("tz", "fl"):
        ok = 0
        for v, short in data:
            v0, v1, v2 = (v[i] for i in order)
            det = (v1[0]-v0[0])*(v2[1]-v0[1]) - (v2[0]-v0[0])*(v1[1]-v0[1])
            a = abs(det); S = N - 1 + a.bit_length(); r = (1 << S) // a
            sg = 1 if det > 0 else -1
            p1 = 16*(v1[2]-v0[2])*(v2[1]-v0[1]) * r * sg
            p2 = 16*(v2[2]-v0[2])*(v1[1]-v0[1]) * r * sg
            f = tz if rnd == "tz" else fl
            gx = f(p1, P) - f(p2, P)        # gradient * 2^(S-P)
            if S - P < 6: break
            short_m = abs(gx) * 32 < (1 << (S - P))
            ok += short_m == short
        results.append((ok, order, N, P, rnd))
results.sort(reverse=True); print(results[:8])
