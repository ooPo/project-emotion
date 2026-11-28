"""Asks a PS2 (or the emulator) for an EFU instruction's results over any list of inputs, 500 to
a program, with a loop: ask(name, inputs) -> list of result words, each input four words (the
lanes x, y, z, w). The console's answers are kept in build/efu/<key>.pkl, so a list asked once
is free to ask again. Used by the efu-*.py scripts here."""
import importlib.machinery, importlib.util, sys, os, struct, pickle, hashlib, pathlib
os.environ.setdefault("PS2EMU_BUILD", "release")
sys.dont_write_bytecode = True
_l = importlib.machinery.SourceFileLoader("vp", "scripts/vu-probe"); _s = importlib.util.spec_from_loader("vp", _l)
vp = importlib.util.module_from_spec(_s); _l.exec_module(vp)
KEEP = pathlib.Path("build/efu"); KEEP.mkdir(parents=True, exist_ok=True)
PER = 500
GROUP = vp.GROUP
def lqi(ft, is_, dest=15): return GROUP | (dest << 21) | (ft << 16) | (is_ << 11) | 0x37C
def sqi(fs, it, dest=15): return GROUP | (dest << 21) | (it << 16) | (fs << 11) | 0x37D
def isubiu(it, is_, value): return (0x09 << 25) | (((value >> 11) & 0xF) << 21) | (it << 16) | (is_ << 11) | (value & 0x7FF)
def ibne(it, is_, offset): return (0x29 << 25) | (it << 16) | (is_ << 11) | (offset & 0x7FF)
def program(name, inputs):
    op, lane = vp.EFU_OPS[name]
    p = vp.Program()
    for i, quad in enumerate(inputs): p.quadword(i, list(quad))
    p.pair(vp.iaddiu(1, 0, 0)); p.pair(vp.iaddiu(2, 0, PER)); p.pair(vp.iaddiu(3, 0, len(inputs)))
    start = len(p.pairs)
    p.pair(lqi(1, 1)); p.nops(4)
    p.pair(vp.efu(op, 1, 0)); p.pair(vp.WAITP); p.pair(vp.mfp(2)); p.nops(4)
    p.pair(sqi(2, 2)); p.pair(isubiu(3, 3, 1)); p.nops(3)
    p.pair(ibne(3, 0, start - (len(p.pairs) + 1))); p.pair()
    return p
def ask(name, inputs, emulator=False):
    """inputs: a list of 4-tuples of words. Returns the result word (x lane of P) for each."""
    inputs = [tuple(q) for q in inputs]
    key = hashlib.sha1((name + repr(inputs) + ("emu" if emulator else "")).encode()).hexdigest()[:16]
    kept = KEEP / f"{name}-{key}.pkl"
    if kept.exists(): return pickle.load(open(kept, "rb"))
    out = []
    chunks = [inputs[i:i + PER] for i in range(0, len(inputs), PER)]
    for at in range(0, len(chunks), 40):                 # 40 programs a run
        programs = [program(name, c) for c in chunks[at:at + 40]]
        blob = vp.commands(programs)
        if emulator:
            raw = vp.run_in_emulator(blob, [])
        else:
            saved = vp.RESULTS; vp.RESULTS = KEEP / "raw"; vp.RESULTS.mkdir(exist_ok=True)
            raw = vp.run_on_ps2(f"ask-{name}", blob, "192.168.1.251", False); vp.RESULTS = saved
        for c, (_, memory) in zip(chunks[at:at + 40], vp.parse(raw, len(programs))):
            out += [vp.word(memory, PER + i) for i in range(len(c))]
    pickle.dump(out, open(kept, "wb"))
    return out
def f(x): return struct.unpack("<I", struct.pack("<f", x))[0]
def fl(w): return struct.unpack("<f", struct.pack("<I", w & 0xFFFFFFFF))[0]
def program_q(kind, inputs):
    """DIV (x lane over y lane), SQRT (x lane) or RSQRT (x over the root of y) through Q, looped."""
    p = vp.Program()
    for i, quad in enumerate(inputs): p.quadword(i, list(quad))
    p.pair(vp.iaddiu(1, 0, 0)); p.pair(vp.iaddiu(2, 0, PER)); p.pair(vp.iaddiu(3, 0, len(inputs)))
    start = len(p.pairs)
    p.pair(lqi(1, 1)); p.nops(4)
    p.pair({"div": vp.div(1, 0, 1, 1), "sqrt": vp.sqrt(1, 0), "rsqrt": vp.rsqrt(1, 0, 1, 1)}[kind])
    p.pair(vp.WAITQ); p.pair(vp.LOWER_NOP, vp.addq(2, 0, vp.XYZW)); p.nops(4)
    p.pair(sqi(2, 2)); p.pair(isubiu(3, 3, 1)); p.nops(3)
    p.pair(ibne(3, 0, start - (len(p.pairs) + 1))); p.pair()
    return p
def ask_q(kind, inputs, emulator=False):
    inputs = [tuple(q) for q in inputs]
    key = hashlib.sha1((kind + repr(inputs) + ("emu" if emulator else "")).encode()).hexdigest()[:16]
    kept = KEEP / f"q-{kind}-{key}.pkl"
    if kept.exists(): return pickle.load(open(kept, "rb"))
    out = []
    chunks = [inputs[i:i + PER] for i in range(0, len(inputs), PER)]
    for at in range(0, len(chunks), 40):
        programs = [program_q(kind, c) for c in chunks[at:at + 40]]
        blob = vp.commands(programs)
        if emulator: raw = vp.run_in_emulator(blob, [])
        else:
            saved = vp.RESULTS; vp.RESULTS = KEEP / "raw"; vp.RESULTS.mkdir(exist_ok=True)
            raw = vp.run_on_ps2(f"ask-{kind}", blob, "192.168.1.251", False); vp.RESULTS = saved
        for c, (_, memory) in zip(chunks[at:at + 40], vp.parse(raw, len(programs))):
            out += [vp.word(memory, PER + i) for i in range(len(c))]
    pickle.dump(out, open(kept, "wb"))
    return out
