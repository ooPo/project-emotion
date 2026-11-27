import pickle
data = pickle.load(open("build/zfit.pkl","rb"))
s={}
for v,sh in data:
    v0,v1,v2=v; det=abs((v1[0]-v0[0])*(v2[1]-v0[1]) - (v2[0]-v0[0])*(v1[1]-v0[1])); s[det]=sh
items=[]
for d,sh in s.items():
    bl=d.bit_length(); assert (d >> max(0,bl-10)) << max(0,bl-10) == d
    mi = d << (10-bl) if bl < 10 else d >> (bl-10)   # m = mi / 2^9
    items.append((mi, sh))
best=[]
for T in range(3, 10):
  for mid in (0, 1):
    for R in range(T+1, 20):
      r0s = {}
      for mi,_ in items:
          mt = mi >> (9-T)                        # m truncated to T fraction bits, mt/2^T
          # r0 = 1 / (mt/2^T + mid*half ulp), to R fraction bits, truncated
          r0s[mi] = (2**(R+T+1)) // (2*mt + mid)
      for P in list(range(8, 40)):
        for N in range(16, 44):
          ok = 0
          for mi, short in items:
              r0 = r0s[mi]
              sh_ = 9 + R - P
              ei = (mi*r0) >> sh_ if sh_ >= 0 else (mi*r0) << -sh_
              tm = (1 << (P+1)) - ei
              sh2 = R + P - N
              r1 = (r0*tm) >> sh2 if sh2 >= 0 else (r0*tm) << -sh2
              ok += (r1*mi < (1 << (N+9))) == short
          best.append((ok, T, mid, R, P, N))
best.sort(key=lambda r: -r[0]); print(len(items), best[:15])
