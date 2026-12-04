"""Traces a VIF's progress cycle by cycle, with its VU as the clock.

A sampler program, sent once and left in the VU's code memory, loads one cell of data memory
on 31 cycles in a row and then stores the 31, over and over. Each test after that is one
transfer: an MSCAL of the sampler in its first word, and behind it a stream that writes a
count to the cell, time and again, in one of several forms. What each load saw says how many
writes had landed by that cycle, so every write's cycle is known, counted from the program's
first. The sampler is blind while it stores, so each stream is sent twice, the second time to
an entry 31 cycles later.

What a PS2 answered, 2026-12-04: nothing. No write lands while the sampler runs, since a
VIF's write waits for a cycle the VU isn't loading or storing in, and the decoder here, which
expects counts, stops on that. scan.py, which uses this file's streams, asks again with the
loads out of the way.

usage: trace.py [--emulator] [--offline] [--only <text>] [--list]
"""
import importlib.machinery, importlib.util, pathlib, struct, sys
sys.dont_write_bytecode = True
ROOT = pathlib.Path(__file__).resolve().parents[3]
_l = importlib.machinery.SourceFileLoader("vp", str(ROOT / "scripts/vif-unpack-probe"))
_s = importlib.util.spec_from_loader("vp", _l)
vp = importlib.util.module_from_spec(_s); _l.exec_module(vp)
vp.RESULTS = ROOT / "build/vif-trace"
vp.RESULTS.mkdir(parents=True, exist_ok=True)

DUMP = 1024
REGS = 31


class Vu:
    def __init__(self, vif0):
        self.vif0 = vif0
        self.windows = 7 if vif0 else 32
        self.cell = 250 if vif0 else 1000
        self.span = self.windows * 2 * REGS

    def sampler(self):
        pairs = vp.NOPS * REGS
        for w in range(self.windows):
            pairs += [(vp.lq(1 + i, 0, self.cell), vp.UPPER_NOP) for i in range(REGS)]
            pairs += [(vp.sq(1 + i, 0, w * REGS + i), vp.UPPER_NOP) for i in range(REGS)]
        return vp.vu_program(pairs)

    def upload(self):
        t = vp.Test(f"{'VIF0' if self.vif0 else 'VIF1'}: the sampler")
        t.vif0 = self.vif0
        t.put(vp.code(0x01, 0, 0x0101), vp.code(0x05, 0, 0), vp.code(0x20), 0)
        program = self.sampler()
        for at in range(0, len(program), 512):
            chunk = program[at:at + 512]
            t.put(vp.code(0x4A, (len(chunk) // 2) & 0xFF, at // 2), *chunk)
        t.put(*[0] * (-len(t.words) % 4))
        return t


def write(vu, form, value):
    """The words of one write of `value` to the cell."""
    if form == "s":
        return [vp.code(0x60, 1, vu.cell), value]
    if form == "v2":
        return [vp.code(0x64, 1, vu.cell), value, 0]
    if form == "v3":
        return [vp.code(0x68, 1, vu.cell), value, 0, 0]
    if form == "v4":
        return [vp.code(0x6C, 1, vu.cell), value, 0, 0, 0]
    raise ValueError(form)


# Each stream: a name, the NOPs between the MSCAL and it, and what makes one round of it,
# given the VU and the count to write.
SCRATCH = 0x80  # Where bulk UNPACKs go, away from the cell and, on VU1, from most results


def stream_rounds():
    def bulk(command, vectors, words):
        def make(vu, n):
            scratch = 220 if vu.vif0 else 1010
            return ([vp.code(command, vectors, scratch)] + [0x3F800000] * words +
                    write(vu, "s", n) + [0])
        return make
    return {
        "v3 a quadword": (3, lambda vu, n: write(vu, "v3", n)),
        "v3 astride": (0, lambda vu, n: write(vu, "v3", n)),
        "s twice a quadword": (3, lambda vu, n: write(vu, "s", 2 * n - 1) + write(vu, "s", 2 * n)),
        "s and two nops": (3, lambda vu, n: write(vu, "s", n) + [0, 0]),
        "s and six nops": (3, lambda vu, n: write(vu, "s", n) + [0] * 6),
        "v4 five words": (3, lambda vu, n: write(vu, "v4", n)),
        "v2 three words": (3, lambda vu, n: write(vu, "v2", n)),
        "three v4-32 and s": (3, bulk(0x6C, 3, 12)),
        "four v3-32 and s": (3, bulk(0x68, 4, 12)),
        "six v2-32 and s": (3, bulk(0x64, 6, 12)),
        "twelve s-32 and s": (3, bulk(0x60, 12, 12)),
        "seven v4-32 and s": (3, lambda vu, n: [vp.code(0x6C, 7, 220 if vu.vif0 else 1010)] +
                              [0x3F800000] * 28 + write(vu, "s", n) + [0]),
    }


def tests_of(repeats=2):
    tests, plans = [], []
    for vif0 in (True, False):
        vu = Vu(vif0)
        tests.append(vu.upload()); plans.append(None)
        for name, (nops, make) in stream_rounds().items():
            for repeat in range(repeats):
                for phase in (0, REGS):
                    t = vp.Test(f"{'VIF0' if vif0 else 'VIF1'}: {name}, phase {phase}, run {repeat}")
                    t.vif0 = vif0
                    t.runs_programs = True
                    t.put(vp.code(0x14, 0, REGS - phase), *[0] * nops)
                    n = 1
                    per_write = []
                    # Enough rounds to outlast the sampler at two cycles a quadword.
                    while len(t.words) < vu.span * 2 + 64:
                        round_ = make(vu, n)
                        t.put(*round_)
                        n += 1
                    t.put(*[0] * (-len(t.words) % 4))
                    tests.append(t)
                    plans.append((vif0, name, phase, repeat))
    return tests, plans


def data_of(tests):
    out = bytearray(b"VIFPROB2")
    for test in tests:
        packet = test.packet()
        dump = DUMP | int(test.vif0) << 31
        out += struct.pack("<IIII", len(packet) // 16, dump, 0xFFFFFFFF, 0)
        out += bytes(-len(out) % 16)
        out += packet
    return bytes(out) + struct.pack("<IIII", 0, 0, 0, 0)


def parse(raw, count):
    size = 32 * 4 + DUMP * 16
    out = []
    for n in range(count):
        chunk = raw[n * size:(n + 1) * size]
        out.append((struct.unpack("<32I", chunk[:128]), struct.unpack(f"<{DUMP * 4}I", chunk[128:])))
    return out


def traces(raw, tests, plans):
    """{(vif0, name, repeat): {cycle: writes landed}}, both phases together."""
    merged = {}
    for test, plan, (registers, memory) in zip(tests, plans, parse(raw, len(tests))):
        if plan is None:
            continue
        vif0, name, phase, repeat = plan
        vu = Vu(vif0)
        seen = merged.setdefault((vif0, name, repeat), {})
        for w in range(vu.windows):
            for i in range(REGS):
                x = memory[(w * REGS + i) * 4]
                seen[phase + w * 2 * REGS + i] = 0 if x >> 24 == 0xA5 else x if x < 100000 else -1
    return merged


def lands(seen):
    """When each write landed: the first cycle a load saw it, with whether the cycle before
    was looked at too (so the time is exact)."""
    out = {}
    last = 0
    for cycle in sorted(seen):
        value = seen[cycle]
        if value < 0:
            continue
        for n in range(last + 1, value + 1):
            out[n] = cycle
        last = max(last, value)
    return out


def main():
    tests, plans = tests_of()
    if "--list" in sys.argv:
        for t in tests:
            print(len(t.words) // 4, t.label)
        return
    data = data_of(tests)
    name = "trace"
    if "--emulator" in sys.argv:
        kept = vp.RESULTS / "emulator.out"
        raw = kept.read_bytes() if "--kept" in sys.argv else vp.run_in_emulator(data, "vif-trace")
        kept.write_bytes(raw)
    else:
        raw = vp.run_on_ps2(name, data, "192.168.1.251", "--offline" in sys.argv)
    only = sys.argv[sys.argv.index("--only") + 1] if "--only" in sys.argv else ""
    for (vif0, kind, repeat), seen in traces(raw, tests, plans).items():
        label = f"{'VIF0' if vif0 else 'VIF1'} {kind} run {repeat}"
        if only not in label:
            continue
        when = lands(seen)
        order = sorted(when)
        back = sum(1 for a, b in zip(sorted(seen), sorted(seen)[1:]) if seen[b] < seen[a])
        odd = sum(1 for v in seen.values() if v < 0)
        steps = [when[order[0]]] + [when[b] - when[a] for a, b in zip(order, order[1:])]
        print(f"{label}: {len(order)} writes seen, first at cycle {steps[0]}"
              + (f", {back} samples went backwards" if back else "")
              + (f", {odd} samples weren't counts" if odd else ""))
        print("   steps:", " ".join(str(s) for s in steps[1:]))


if __name__ == "__main__":
    main()
