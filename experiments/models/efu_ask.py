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
FPU_CODES = {"div": 0, "sqrt": 1, "rsqrt": 2, "mul": 3, "add": 4, "sub": 5, "mula": 6, "adda": 7,
             "madd": 8, "msub": 9, "madda": 10, "msuba": 11, "flags": 12, "set-flags": 13}
def ask_fpu(kind, pairs, emulator=False):
    """The EE FPU on the console, through tests/hardware/fpu_div_probe.c: for a kind in FPU_CODES,
    pairs of words in and a list of result words out. With kind "steps" each case is (kind, a, b), and
    the accumulator and flags carry from one to the next. With emulator, our reference machine answers
    instead (build/dev/src/ps2emu and the BIOS in build/)."""
    import subprocess
    pairs = [tuple(p) for p in pairs]
    key = hashlib.sha1(("fpu" + kind + repr(pairs)).encode()).hexdigest()[:16]
    kept = KEEP / f"fpu-{kind}-{key}.pkl"
    if kept.exists() and not emulator: return pickle.load(open(kept, "rb"))
    work = pathlib.Path("build/fpudiv"); work.mkdir(parents=True, exist_ok=True)
    elf = work / "fpu_div_probe.elf"; src = pathlib.Path("tests/hardware/fpu_div_probe.c")
    if not elf.exists() or elf.stat().st_mtime < src.stat().st_mtime:
        subprocess.run(["scripts/ps2dev", "sh", "-c",
                        "mips64r5900el-ps2-elf-gcc -O2 -G0 -Wall -D_EE -I$PS2SDK/ee/include -I$PS2SDK/common/include "
                        "-T$PS2SDK/ee/startup/linkfile -L$PS2SDK/ee/lib -Wl,-zmax-page-size=128 "
                        "tests/hardware/fpu_div_probe.c -o build/fpudiv/fpu_div_probe.elf -lkernel"], check=True)
    if kind == "steps":  # Each case names its own instruction, (kind, a, b), and ACC carries on
        cases = [(FPU_CODES[k], a, b) for k, a, b in pairs]
    else:
        cases = [(FPU_CODES[kind], a, b) for a, b in pairs]
    (work / "fpu.in").write_bytes(struct.pack("<I", len(cases)) + b"".join(struct.pack("<3I", *c) for c in cases))
    (work / "fpu.out").unlink(missing_ok=True)
    if emulator:
        bios = "bios/SCPH-39001_BIOS_V7_USA_160.BIN"
        r = subprocess.run([f"build/{os.environ.get('PS2EMU_BUILD', 'release')}/src/ps2emu", "--reference" if emulator != "jit" else "--software-gs",
                            "--console-takes-writes", "--stop-on", "fpu_div_probe finished", "--host", str(work),
                            "--bios", str(bios), "--elf", str(elf), str(294_912_000 * 60)], capture_output=True, text=True)
        assert "fpu_div_probe finished: ok" in r.stdout + r.stderr, (r.stdout + r.stderr)[-400:]
        raw = (work / "fpu.out").read_bytes()
        return list(struct.unpack(f"<{len(raw) // 4}I", raw))
    r = subprocess.run(["scripts/ps2link", "--reset", "--host", "192.168.1.251", "--root", str(work), "--marker",
                        "fpu_div_probe finished", "--timeout", "60", "fpu_div_probe.elf"], capture_output=True, text=True)
    raw = (work / "fpu.out").read_bytes()
    out = list(struct.unpack(f"<{len(raw) // 4}I", raw))
    assert len(out) == len(pairs), (r.stdout[-300:], r.stderr[-300:])
    pickle.dump(out, open(kept, "wb"))
    return out
