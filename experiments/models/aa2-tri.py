import pickle, collections
d = pickle.load(open("build/aa2.pkl", "rb"))
ps2, emu = d["antialiased-2"]
W, C = 512, 32
ch = lambda v: tuple((v >> s) & 0xFF for s in (0, 8, 16, 24))
st = collections.Counter(); ex = []
for i in range(len(ps2)):
    if ps2[i] == emu[i]: continue
    x, y = i % W, i // W; index = (y // C) * 16 + x // C
    if index % 4 != 3: continue
    variant = ["flat", "blended", "gouraud", "fogged"][(index // 4) % 4]
    P, E = ch(ps2[i]), ch(emu[i])
    fringe = E[3] < 128 or P[3] < 128
    dmax = max(abs(a - b) for a, b in zip(P[:3], E[:3]))
    st[(variant, "fringe" if fringe else "inside", "alpha same" if P[3] == E[3] else f"alpha off", "rgb off<=2" if dmax <= 2 else "rgb off>2")] += 1
    if variant == "gouraud" and len(ex) < 12: ex.append((x, y, P, E))
for k, n in sorted(st.items()): print(k, n)
for e in ex: print(e)
