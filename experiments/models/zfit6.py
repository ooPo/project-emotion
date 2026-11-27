import pickle
data = pickle.load(open("build/zfit.pkl","rb"))
s={}
for v,sh in data:
    v0,v1,v2=v; det=abs((v1[0]-v0[0])*(v2[1]-v0[1]) - (v2[0]-v0[0])*(v1[1]-v0[1])); s[det]=sh
items=[]
for d,sh in s.items():
    bl=d.bit_length(); mi = d << (10-bl) if bl < 10 else d >> (bl-10)
    items.append((mi, sh))
def shr(x, n): return x >> n if n >= 0 else x << -n
best=[]
for T in (6,7,8,9):
  for mid in (0,1):
    for R in range(T+1, T+5):
      r0s={mi:(2**(R+T+1))//(2*(mi>>(9-T))+mid) for mi,_ in items}
      for Q in range(14, 36):
        r1s={}
        for mi,_ in items:
            r0=r0s[mi]; t1=(1<<(9+R+1)) - mi*r0
            r1s[mi]=shr(r0*t1, 2*R+9-Q)
        for P in range(26, 42):
          for N in (31,32,33):
            ok=0
            for mi,short in items:
                r1=r1s[mi]; e2=shr(mi*r1, 9+Q-P); t2=(1<<(P+1))-e2
                r2=shr(r1*t2, Q+P-N)
                ok += (r2*mi < (1<<(N+9))) == short
            best.append((ok,T,mid,R,Q,P,N))
best.sort(key=lambda r:-r[0]); print(best[:15])
