"""Asks a PS2 to draw Gouraud triangles and read the frame back, any number of frames to a run:
ask(frames) -> a list of frames of 512 x 256 pixels (RGBA words), where each frame is a list of
(vertices, scissor), a vertex (x, y, (r, g, b)) in sixteenths of a pixel and a scissor (x0, y0,
x1, y1). Answers are kept in build/gs-ask, so a list asked once is free to ask again. Used by
the gouraud-*.py scripts here; scripts/gs-probe has the suites that are kept."""
import importlib.machinery, importlib.util, sys, os, struct, pickle, hashlib, pathlib, subprocess, time
sys.dont_write_bytecode = True
_l = importlib.machinery.SourceFileLoader("gp", "scripts/gs-probe"); _s = importlib.util.spec_from_loader("gp", _l)
gp = importlib.util.module_from_spec(_s); _l.exec_module(gp)
_l2 = importlib.machinery.SourceFileLoader("gi", "scripts/gs-interpolation"); _s2 = importlib.util.spec_from_loader("gi", _l2)
gi = importlib.util.module_from_spec(_s2); _l2.exec_module(gi)
KEEP = pathlib.Path("build/gs-ask"); KEEP.mkdir(parents=True, exist_ok=True)
PER_RUN = 6
def commands_for(frames, depth=False, fog=None, textured=False):
    """With depth, a vertex's third part is its Z, and the Z buffer is what's read back. With fog,
    a colour to fog toward, a vertex's third part is (r, g, b, fog). Textured, every triangle
    is modulated by a texture of 0x80 throughout, which leaves its colour as it is."""
    c = gp.Commands()
    gp.setup(c, z_writes=depth)
    if textured:
        gp.upload(c, gp.TEXTURE_PAGE * 32, 1, gp.PSMCT32, 64, 64, [0x80808080] * 4096)
        c.reg(gp.TEX0_1, (gp.TEXTURE_PAGE * 32) | (1 << 14) | (gp.PSMCT32 << 20) | (6 << 26) | (6 << 30) | (1 << 34))
        c.reg(gp.TEX1_1, 1); c.reg(gp.CLAMP_1, 0)
    for frame in frames:
        gp.clear(c)
        for vertices, scissor in frame:
            gp.scissor(c, *scissor)
            c.reg(gp.PRIM, gp.TRIANGLE | gp.GOURAUD | (gp.FOGGED if fog is not None else 0) | ((gp.TEXTURED | gp.USE_UV) if textured else 0))
            if fog is not None: c.reg(gp.FOGCOL, fog)
            for x, y, value in vertices:
                if textured: c.reg(gp.UV, 0)
                if fog is not None:
                    gp.color(c, value[0], value[1], value[2], 0x80)
                    c.reg(gp.XYZF2, x | (y << 16) | (value[3] << 56))
                elif depth:
                    gp.color(c, 0x40, 0x40, 0x40, 0x80)
                    gp.vertex(c, x, y, value)
                else:
                    gp.color(c, value[0], value[1], value[2], 0x80)
                    gp.vertex(c, x, y)
        c.read(gp.Z_PAGE if depth else gp.FRAME_PAGE, gp.PSMZ32 if depth else gp.PSMCT32)
    return c.bytes()
def ask(frames, emulator=False, depth=False, fog=None, textured=False):
    frames = [[(tuple((x, y, value if isinstance(value, int) else tuple(value)) for x, y, value in verts), tuple(sc)) for verts, sc in frame] for frame in frames]
    key = hashlib.sha1((repr(frames) + ("emu" if emulator else "") + ("depth" if depth else "") + ("" if fog is None else "fog%x" % fog) + ("tex" if textured else "")).encode()).hexdigest()[:16]
    kept = KEEP / f"{key}.pkl"
    if kept.exists(): return pickle.load(open(kept, "rb"))
    out = []
    size = gp.WIDTH * gp.HEIGHT * 4
    for at in range(0, len(frames), PER_RUN):
        blob = commands_for(frames[at:at + PER_RUN], depth, fog, textured)
        n = len(frames[at:at + PER_RUN])
        part = KEEP / ("run-" + hashlib.sha1(blob + (b"emu" if emulator else b"")).hexdigest()[:16] + ".bin")
        if part.exists():                       # A run answered before, as when a later one failed
            raw = part.read_bytes()
        elif emulator:
            raw = gp.run_in_emulator(blob, "ask")
        else:
            gp.build_probe()
            for attempt in range(4):            # The console now and then misses a run
                (gp.WORK / "probe.cmd").write_bytes(blob); (gp.WORK / "probe.out").unlink(missing_ok=True)
                r = subprocess.run([gp.ROOT / "scripts/ps2link", "--reset", "--host", "192.168.1.251", "--root", gp.WORK,
                                    "--marker", "gs_probe finished", "--timeout", "60", "gs_probe.elf"], capture_output=True, text=True)
                out_file = gp.WORK / "probe.out"
                if out_file.exists() and out_file.stat().st_size == n * size:
                    break
                time.sleep(3)
            raw = (gp.WORK / "probe.out").read_bytes()
            part.write_bytes(raw)
        assert len(raw) == n * size, (len(raw), n * size)
        out += [struct.unpack(f"<{gp.WIDTH * gp.HEIGHT}I", raw[i * size:(i + 1) * size]) for i in range(n)]
    pickle.dump(out, open(kept, "wb"))
    return out
def score(frame, pixels, model=None):
    """For each triangle of a frame and each channel: (pixels the model gets wrong, pixels in all)."""
    model = model or gi.block_model
    owner = {}
    for n, (v, sc) in enumerate(frame):
        for y, xs in gi.covered(list(v), sc).items():
            for x in xs: owner[(x, y)] = n
    res = {}
    rules = {}
    for (x, y), n in owner.items():
        v = list(frame[n][0])
        for ch in range(3):
            if (n, ch) not in rules: rules[(n, ch)] = model(v, None, ch)
            lo = min(p[2][ch] for p in v); hi = max(p[2][ch] for p in v)
            want = max(lo, min(hi, rules[(n, ch)](x, y)))
            got = (pixels[y * gp.WIDTH + x] >> (8 * ch)) & 0xFF
            r = res.setdefault((n, ch), [0, 0]); r[0] += want != got; r[1] += 1
    return res
