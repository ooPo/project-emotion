"""Asks when a stream's writes land without getting in their way, and how a program's own
loads get in their way.

trace.py's sampler, loading on every cycle, stopped every UNPACK for as long as it ran: a VIF's
write to the VU's memory waits for the VU's own accesses. So here a program is NOPs and then
eight loads of the cell in a row, entered late or early to put the first load at any cycle
wanted after the MSCAL: one group of samples a run, nothing disturbed before it. And sparse
samplers, a load and then K NOPs, 31 times, show how many free cycles a write wants.

Then what each code and each form of UNPACK costs (costs0 to costs2), every vector of one long
UNPACK (v4a to v4d), and the first vectors of later bursts (later0 to later3). The kept suite
that came of it is scripts/vif-unpack-probe's vif-timing-4; a PS2's answers to each scan here
are in build/vif-trace, which isn't kept.

usage: scan.py <name> [--emulator] [--offline] [--groups]
       name: rule, first, kinds0 to kinds3, costs0 to costs2, v4a to v4d, later0 to later3
"""
import importlib.machinery, pathlib, struct, sys
sys.dont_write_bytecode = True
HERE = pathlib.Path(__file__).resolve().parent
T = importlib.machinery.SourceFileLoader("trace", str(HERE / "trace.py")).load_module()
vp = T.vp
DUMP = 64
GROUP = 8


class Vu:
    def __init__(self, vif0):
        self.vif0 = vif0
        self.name = "VIF0" if vif0 else "VIF1"
        self.cell = 250 if vif0 else 1000
        self.nops = 380 if vif0 else 1000
        self.prefix = 8 if vif0 else 16
        self.sparse = {1: self.nops + 22} if vif0 else {1: 1024, 2: 1140, 3: 1290, 5: 1470}

    def programs(self):
        """(address, words) of each: the scan's, then the sparse samplers'."""
        scan = (vp.NOPS * self.nops + [(vp.lq(1 + i, 0, self.cell), vp.UPPER_NOP) for i in range(GROUP)] +
                vp.NOPS * 4 + [(vp.sq(1 + i, 0, i), vp.UPPER_NOP) for i in range(GROUP)])
        out = [(0, vp.vu_program(scan))]
        for k, at in self.sparse.items():
            pairs = vp.NOPS * self.prefix
            for i in range(31):
                pairs += [(vp.lq(1 + i, 0, self.cell), vp.UPPER_NOP)] + vp.NOPS * k
            pairs += [(vp.sq(1 + i, 0, 8 + i), vp.UPPER_NOP) for i in range(31)]
            out.append((at, vp.vu_program(pairs)))
        return out

    def upload(self):
        t = vp.Test(f"{self.name}: the programs")
        t.vif0 = self.vif0
        t.put(vp.code(0x01, 0, 0x0101), vp.code(0x05, 0, 0), vp.code(0x20), 0)
        for at, program in self.programs():
            for part in range(0, len(program), 512):
                chunk = program[part:part + 512]
                t.put(vp.code(0x4A, (len(chunk) // 2) & 0xFF, at + part // 2), *chunk)
        t.put(*[0] * (-len(t.words) % 4))
        return t


def stream_test(vu, label, entry, nops, make, cycles):
    t = vp.Test(label)
    t.vif0, t.runs_programs = vu.vif0, True
    t.put(vp.code(0x14, 0, entry), *[0] * nops)
    n = 1
    while len(t.words) < cycles * 2 + 64:
        t.put(*make(vu, n))
        n += 1
    t.put(*[0] * (-len(t.words) % 4))
    return t


def cost_rounds():
    """Streams that time one code or one form of UNPACK: each a prologue (padded to three
    words behind the MSCAL) and what makes a round, which writes the count once."""
    c = vp.code
    def s(vu, n):
        return [c(0x60, 1, vu.cell), n]
    def with_code(*words):
        return lambda vu, n: list(words) + s(vu, n)
    def form(command, words, shift=0):
        return lambda vu, n: [c(command, 1, vu.cell), n << shift] + [0] * (words - 1)
    out = {
        "s alone": ([], s),
        "nop": ([], with_code(0)),
        "stcycl": ([], with_code(c(0x01, 0, 0x0101))),
        "offset": ([], with_code(c(0x02, 0, 0))),
        "base": ([], with_code(c(0x03, 0, 0))),
        "itop": ([], with_code(c(0x04, 0, 0))),
        "stmod": ([], with_code(c(0x05, 0, 0))),
        "mark": ([], with_code(c(0x07, 0, 0x55))),
        "stmask": ([], with_code(c(0x20), 0)),
        "strow": ([], with_code(c(0x30), 0, 0, 0, 0)),
        "stcol": ([], with_code(c(0x31), 0, 0, 0, 0)),
        "s-16": ([], form(0x61, 1)),
        "s-8": ([], form(0x62, 1)),
        "v2-16": ([], form(0x65, 1)),
        "v2-8": ([], form(0x66, 1)),
        "v3-16": ([], form(0x69, 2)),
        "v3-8": ([], form(0x6A, 1)),
        "v4-16": ([], form(0x6D, 2)),
        "v4-8": ([], form(0x6E, 1)),
        "v4-5": ([], form(0x6F, 1)),
        "s masked": ([], form(0x70, 1)),
        "s unsigned": ([], lambda vu, n: [c(0x60, 1, vu.cell | 1 << 14), n]),
        "s and one filled": ([c(0x01, 0, 0x0201)], lambda vu, n: [c(0x60, 2, vu.cell), n]),
        "s and three filled": ([c(0x01, 0, 0x0401)], lambda vu, n: [c(0x60, 4, vu.cell), n]),
        "s and one skipped": ([c(0x01, 0, 0x0102)], lambda vu, n: [c(0x60, 2, vu.cell - 2), 0, n]),
        "two v4-32": ([], lambda vu, n: [c(0x6C, 2, vu.cell - 1), 0, 0, 0, 0, n, 0, 0, 0]),
        "four v4-32": ([], lambda vu, n: [c(0x6C, 4, vu.cell - 3)] + [0] * 12 + [n, 0, 0, 0]),
        "four s-32": ([], lambda vu, n: [c(0x60, 4, vu.cell - 3), 0, 0, 0, n]),
    }
    return out


def costs(name, kinds, cycles, vif0=False):
    rounds = cost_rounds()
    vu = Vu(vif0)
    tests, plans = [vu.upload()], [None]
    for kind in kinds:
        prologue, make = rounds[kind]
        for c in range(cycles):
            t = vp.Test(f"{vu.name}: {kind}")
            t.vif0, t.runs_programs = vu.vif0, True
            t.put(vp.code(0x14, 0, vu.nops - c), *prologue, *[0] * (3 - len(prologue)))
            n = 1
            while len(t.words) < c * 2 + 96:
                t.put(*make(vu, n))
                n += 1
            t.put(*[0] * (-len(t.words) % 4))
            tests.append(t); plans.append((kind, c))
    table = {}
    for plan, memory in zip(plans, run(name, tests)):
        if plan is not None:
            table.setdefault(plan[0], {})[plan[1]] = memory[0]
    for kind, seen in table.items():
        values = [seen[c] >> 3 if kind == "v4-5" else seen[c] for c in sorted(seen)]
        lands = {}
        for c in range(len(values) - 1):
            for n in range(1, min(values[c], values[c + 1]) + 1):
                lands.setdefault(n, c)
        order = sorted(lands)
        steps = [lands[b] - lands[a] for a, b in zip(order, order[1:])]
        words = len(rounds[kind][1](vu, 1))
        print(f"{vu.name} {kind:20} {words:2} words a round; lands at", " ".join(str(lands[n]) for n in order),
              " steps", " ".join(str(x) for x in steps))


def long_unpack(name, vif0, vectors, first, last, step, form=0x6C, words=4, lead=2):
    """One long UNPACK right behind the MSCAL and `lead` NOPs, each of its vectors timed: the
    UNPACK is aimed so that vector j lands on the cell, and the load is put at each cycle of
    a stretch after the soonest it could land."""
    vu = Vu(vif0)
    top = 256 if vif0 else 1024
    tests, plans = [vu.upload()], [None]
    for j in vectors:
        for c in range(2 * j + first, 2 * j + last, step):
            if c >= vu.nops:
                continue
            t = vp.Test(f"{vu.name}: vector {j}")
            t.vif0, t.runs_programs = vu.vif0, True
            base = vu.cell - j
            count = min(64, top - base)
            t.put(vp.code(0x14, 0, vu.nops - c), vp.code(0x01, 0, 0x0101), *[0] * (lead - 1))
            data = []
            for v in range(count):
                data += [v + 1] + [0] * (words - 1)
            t.put(vp.code(form, count, base), *data)
            # Then the same to a place nothing looks at, so the stream goes on.
            while len(t.words) < (c + 64) * 2:
                t.put(vp.code(form, 5, 100 if vif0 else 900), *[0] * (5 * words))
            t.put(*[0] * (-len(t.words) % 4))
            tests.append(t); plans.append((j, c))
    table = {}
    for plan, memory in zip(plans, run(name, tests)):
        if plan is not None:
            table.setdefault(plan[0], {})[plan[1]] = memory[0]
    for j, seen in sorted(table.items()):
        cycles = sorted(seen)
        marks = "".join("#" if seen[c] == j + 1 else "." if seen[c] == 0 else "?" for c in cycles)
        landed = next((c for c in cycles if seen[c] == j + 1), None)
        print(f"{vu.name} vector {j:2}: from cycle {cycles[0]:3} by {step}: {marks}  first seen at {landed}")


def data_of(tests):
    out = bytearray(b"VIFPROB2")
    for test in tests:
        packet = test.packet()
        out += struct.pack("<IIII", len(packet) // 16, DUMP | int(test.vif0) << 31, 0xFFFFFFFF, 0)
        out += bytes(-len(out) % 16)
        out += packet
    return bytes(out) + struct.pack("<IIII", 0, 0, 0, 0)


def run(name, tests):
    data = data_of(tests)
    if "--emulator" in sys.argv:
        raw = vp.run_in_emulator(data, "vif-scan")
    else:
        raw = vp.run_on_ps2(name, data, "192.168.1.251", "--offline" in sys.argv)
    size = 32 * 4 + DUMP * 16
    out = []
    for n in range(len(tests)):
        chunk = raw[n * size:(n + 1) * size]
        memory = struct.unpack(f"<{DUMP * 4}I", chunk[128:])
        out.append([0 if memory[i * 4] >> 24 == 0xA5 else memory[i * 4] for i in range(DUMP)])
    return out


def rule():
    """The sparse samplers over a write a quadword, and over two a quadword."""
    rounds = T.stream_rounds()
    tests, plans = [], []
    for vif0 in (True, False):
        vu = Vu(vif0)
        tests.append(vu.upload()); plans.append(None)
        for kind in ("v3 a quadword", "s twice a quadword", "v4 five words"):
            nops, make = rounds[kind]
            for k, at in vu.sparse.items():
                for repeat in range(2):
                    tests.append(stream_test(vu, f"{vu.name}: {kind}, a load every {k + 1} cycles", at,
                                             nops, make, vu.prefix + 31 * (k + 1) + 40))
                    plans.append((vu, kind, k))
    for test, plan, memory in zip(tests, plans, run("rule", tests)):
        if plan is None:
            continue
        vu, kind, k = plan
        print(f"{test.label:52} first load at cycle {vu.prefix}:", " ".join(str(v) for v in memory[8:39]))


def scan(name, kinds, cycles, step, vifs=(True, False), repeats=1):
    rounds = T.stream_rounds()
    tests, plans = [], []
    for vif0 in vifs:
        vu = Vu(vif0)
        tests.append(vu.upload()); plans.append(None)
        for kind in kinds:
            nops, make = rounds[kind]
            for repeat in range(repeats):
                for c in range(0, min(cycles, vu.nops), step):
                    tests.append(stream_test(vu, f"{vu.name}: {kind}", vu.nops - c, nops, make, c + 48))
                    plans.append((vu.name, kind, repeat, c))
    table = {}
    for plan, memory in zip(plans, run(name, tests)):
        if plan is not None:
            table.setdefault(plan[:3], {})[plan[3]] = memory[:GROUP]
    for (vif, kind, repeat), rows in table.items():
        # A write's cycle: the first load of a group that saw it, where the group's first load
        # (which nothing disturbed) didn't, or the group before's last didn't.
        print(f"{vif} {kind} run {repeat}")
        first = [rows[c][0] for c in sorted(rows)]
        print("   first loads, from cycle 0:", " ".join(str(v) for v in first))
        if "--groups" in sys.argv:
            for c, v in sorted(rows.items()):
                print(f"   {c:4}:", " ".join(str(x) for x in v))


if __name__ == "__main__":
    what = sys.argv[1]
    if what == "rule":
        rule()
    elif what == "first":
        scan("first", ("v3 a quadword",), 130, 1, repeats=2)
    elif what.startswith("kinds"):
        kinds = list(T.stream_rounds())
        part = int(what[5:])
        scan(what, kinds[part * 3:part * 3 + 3], 76, 1)
    elif what.startswith("costs"):
        kinds = list(cost_rounds())
        part = int(what[5:])
        costs(what, kinds[part * 10:part * 10 + 10], 46)
    elif what == "v4a":
        long_unpack(what, True, range(0, 12), 0, 58, 2)
    elif what == "v4b":
        long_unpack(what, True, range(12, 24), 0, 58, 2)
    elif what == "v4c":
        long_unpack(what, False, range(0, 12), 0, 58, 2)
    elif what == "v4d":
        long_unpack(what, False, range(12, 24), 0, 58, 2)
    elif what == "later0":
        long_unpack(what, True, (15, 23), 40, 330, 4)
    elif what == "later1":
        long_unpack(what, True, (31, 39, 47), 60, 320, 4)
    elif what == "later2":
        long_unpack(what, False, (15, 23, 31), 20, 240, 3)
    elif what == "later3":
        long_unpack(what, False, (39, 47, 55), 40, 280, 3)
    else:
        sys.exit(__doc__)
