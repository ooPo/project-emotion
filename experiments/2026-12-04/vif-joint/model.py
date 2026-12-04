"""One cycle model of the DMA, a VIF's FIFO and the VIF, scored against everything a PS2 has
said of their timing: the vif-timing suites' loads (both VIFs), the starved and fed look-aheads
of vif-fill/pace.py (VIF1), and vpu-stat's end times (VIF0). Times are EE cycles.

The DMA sends bursts of `burst` quadwords, one every `rate` cycles, the first `first` cycles
after the channel starts. The next burst's first quadword arrives no sooner than `gap` cycles
after the last one's end, and no sooner than `after_room` cycles after the FIFO has room for
`need` quadwords. The VIF pops a quadword when it has none in hand and takes its words one at
a time, each kind at its own cost.
"""
import gzip, importlib.machinery, importlib.util, pathlib, sys
from collections import deque

sys.dont_write_bytecode = True
ROOT = pathlib.Path(__file__).resolve().parents[3]
fit1 = importlib.machinery.SourceFileLoader("fit1", str(ROOT / "experiments/models/vif-fit.py")).load_module()
f2 = importlib.machinery.SourceFileLoader("f2", str(ROOT / "experiments/models/vif-fit2.py")).load_module()
vp = fit1.m

DEFAULT = dict(first=32, rate=2, burst=8, gap=0, need=8, after_room=32,
               code=1, nop=None, mpg=1, data=1, unpack=1, write=0, fill=3, setup=0, mscal=0,
               tie=True)


# Bits a vector takes, by UNPACK's low four bits.
def vector_bits(command):
    vn, vl = command >> 2 & 3, command & 3
    return 16 if (vn, vl) == (3, 3) else (vn + 1) * (32, 16, 8, 5)[vl]


def last_unpack_of(words):
    """The index of the last UNPACK code that is a code, not a program's data."""
    i, last = 0, -1
    while i < len(words):
        w = words[i]
        command, number = (w >> 24) & 0x7F, (w >> 16) & 0xFF
        i += 1
        if command == 0x4A:
            i += 2 * (number or 256)
        elif command == 0x20:
            i += 1
        elif command in (0x30, 0x31):
            i += 4
        elif command & 0x60 == 0x60:
            last = i - 1
            i += ((number or 256) * vector_bits(command & 0xF) + 31) // 32  # CL 1, WL 1 or fills
    return last


def simulate(words, p, capacity, last_unpack=None):
    """Returns when the MSCAL was taken, when each vector of the last UNPACK was written, when
    the last word was taken, and for each read vector of the last UNPACK how its filled
    vectors found the next quadword when they looked into it (a string of S and .)."""
    n_qw = (len(words) + 3) // 4
    burst, rate, gap, need, after_room = p["burst"], p["rate"], p["gap"], p["need"], p["after_room"]
    c_code, c_mpg, c_data, c_unpack, c_write, c_fill = (p["code"], p["mpg"], p["data"], p["unpack"],
                                                        p["write"], p["fill"])
    c_nop = c_code if p["nop"] is None else p["nop"]
    tie = p["tie"]
    arrive, pop = [], []

    def arrival(q):
        """When quadword q reaches the FIFO; those before it have been popped or are known."""
        while len(arrive) <= q:
            k = len(arrive)
            if k == 0:
                at = p["first"]
            elif k % burst == 0:
                at = arrive[-1] + gap
                freed = k - (capacity - need) - 1  # The pop that makes room for `need`
                if freed >= 0:
                    at = max(at, pop[freed] + after_room)
                else:
                    at = max(at, after_room)
            else:
                at = arrive[-1] + rate
            full = k - capacity  # The pop that makes room for one
            if full >= 0:
                at = max(at, pop[full])
            arrive.append(at)
        return arrive[q]

    if last_unpack is None:
        last_unpack = last_unpack_of(words)
    t = 0.0
    pending = 0
    kind = None
    vbits = bits_left = 0
    wl = cl = 1
    cycle_pos = reads_left = 0
    lands, looks, mscal_at, last_taken = [], [], None, 0
    in_last = False
    for q in range(n_qw):
        t = max(t, arrival(q))
        pop.append(t)
        for i in range(q * 4, min(q * 4 + 4, len(words))):
            w = words[i]
            last_taken = t
            if pending == 0:
                command = (w >> 24) & 0x7F
                number = (w >> 16) & 0xFF
                t += c_nop if command == 0 else c_code
                if command == 0x4A:
                    pending, kind = 2 * (number or 256), "mpg"
                elif command == 0x20:
                    pending, kind = 1, "data"
                elif command in (0x30, 0x31):
                    pending, kind = 4, "data"
                elif command == 0x01:
                    cl, wl = w & 0xFF, w >> 8 & 0xFF
                elif command & 0x60 == 0x60:
                    vbits = vector_bits(command & 0xF)
                    number = number or 256
                    reads_left = number if wl <= cl else (number // wl) * cl + min(number % wl, cl)
                    kind = "unpack"
                    pending = (reads_left * vbits + 31) // 32
                    bits_left = vbits
                    in_last = i == last_unpack
                    cycle_pos = 0
                    t += p["setup"]
                elif command == 0x14:
                    mscal_at = last_taken
                    t += p["mscal"]
            elif kind == "unpack":
                pending -= 1
                t += c_unpack
                bits = 32
                while bits and reads_left:
                    take = min(bits, bits_left)
                    bits -= take
                    bits_left -= take
                    if bits_left == 0:
                        reads_left -= 1
                        bits_left = vbits
                        t += c_write
                        if in_last:
                            lands.append(t)
                            looks.append("")
                        if wl > cl:
                            cycle_pos += 1
                            if cycle_pos == cl:
                                cycle_pos = 0
                                for _ in range(wl - cl):
                                    # A filled vector looks at the next vector's start: in hand,
                                    # or in the next quadword if that has come.
                                    if bits == 0 and i % 4 == 3 and in_last and q + 1 < n_qw:
                                        there = arrival(q + 1)
                                        looks[-1] += "." if (there <= t if tie else there < t) else "S"
                                    t += c_fill
                                    if in_last:
                                        lands.append(t)
                if reads_left == 0:
                    pending, kind = 0, None
            else:
                pending -= 1
                t += c_mpg if kind == "mpg" else c_data
    return mscal_at, lands, last_taken, looks


# ---- What the console said.

def load_observations():
    return (fit1.observations("vif-timing", vp.vif_timing_suite) +
            fit1.observations("vif-timing-2", vp.vif_timing_2_suite) +
            fit1.observations("vif-timing-3", vp.vif_timing_3_suite))


def pace_observations():
    """Each test of pace.py: its words, and for each read vector whose fills looked into a new
    quadword what they found: S, . or m (the first starved and a later one fed)."""
    saved = vp.RESULTS
    vp.RESULTS = ROOT / "build/vif-fill"
    out = []
    try:
        tests, plans = [], []
        for (vn, vl) in [(3, 0), (3, 1), (1, 0), (0, 0)]:
            size = [4, 2][vl]
            for wl in range(2, 7):
                for nops in (1, 5, 9, 13, 2, 3):
                    reads = min(96 // wl, 255 // wl)
                    test = vp.Test(f"{vp.FORMATS[(vn, vl)]} WL {wl} behind {nops:2} NOPs")
                    test.put(*[0] * nops, vp.code(0x05, 0, 0), vp.code(0x01, 0, 1 | wl << 8),
                             vp.code(0x60 | vn << 2 | vl, reads * wl, 1 << 14))
                    start = len(test.words) * 4 // size
                    elements = reads * (vn + 1)
                    values = [0x1000 + start + i for i in range(elements + (-elements * size % 4) // size)]
                    test.words += values if size == 4 else [values[i] | values[i + 1] << 16 for i in range(0, len(values), 2)]
                    test.put(0, 0, 0, 0)
                    tests.append(test); plans.append((vn, size, start, wl, reads))
        raw = vp.run_on_ps2("fill-pace", vp.data_of(tests), "", True)
        for test, (vn, size, start, wl, reads), (registers, memory) in zip(tests, plans, vp.parse(raw, len(tests))):
            marks = {}
            for read in range(reads - 1):
                at = start + (read + 1) * (vn + 1)
                byte = at * size
                if byte % 16:
                    continue
                x = memory[(wl * read + 1) * 4]
                same = all(memory[(wl * read + k) * 4] == x for k in range(1, wl))
                mark = ("." if x == 0x1000 + at else "S" if x < 0x1000 + at else "?") if same else "m"
                if mark != "?":
                    marks[read] = mark
            if marks:
                words = test.words + [0] * (-len(test.words) % 4)
                out.append((test.label, words, marks))
    finally:
        vp.RESULTS = saved
    return out


class Data:
    def __init__(self):
        self.loads = load_observations()
        self.pace = pace_observations()
        self.vpu = f2.vpu_observations()


def score_loads(data, p, vif0, starts=[x / 2 for x in range(-24, 120)]):
    """(wrong, total, start): the loads that saw B or not against the model's, at the best
    delay between an MSCAL and its program's first cycle."""
    capacity = 8 if vif0 else 16
    sims = []
    for o in data.loads:
        if o[1] == vif0:
            mscal_at, lands, _, _ = simulate(o[2], p, capacity, o[4])
            sims.append((o, mscal_at, lands))
    best = None
    for start in starts:
        wrong = total = 0
        for (label, _, words, mscal, b, load_times, seen), mscal_at, lands in sims:
            if mscal_at is None:
                total += len(seen); wrong += len(seen)
                continue
            for v, (lt, sn) in enumerate(zip(load_times, seen)):
                if sn is None or v >= len(lands):
                    continue
                total += 1
                wrong += (lands[v] <= mscal_at + start + lt) != sn
        if best is None or wrong < best[0]:
            best = (wrong, total, start)
    return best


def score_pace(data, p, detail=False):
    wrong = total = 0
    rows = []
    for label, words, marks in data.pace:
        _, _, _, looks = simulate(words, p, 16)
        row = []
        for read, mark in marks.items():
            got = looks[read] if read < len(looks) else ""
            mine = "?" if not got else "S" if set(got) == {"S"} else "." if set(got) == {"."} else "m"
            total += 1
            wrong += mine != mark
            row.append(mine if mine == mark else mine.lower() if mine != "." else ",")
        rows.append((label, "".join(row)))
    return (wrong, total, rows) if detail else (wrong, total)


def score_vpu(data, p, detail=False):
    """Cycles by which the model's ends fall outside the console's windows, summed, at the
    best offset between the channel's start and the probe's clock."""
    ends = {name: simulate(f2.VPU_TESTS[name], p, 8)[2] for name in data.vpu}
    best = None
    for offset in range(0, 200, 2):
        miss = 0
        for name, (low, high) in data.vpu.items():
            at = ends[name] + offset
            miss += 0 if low <= at <= high else min(abs(at - low), abs(at - high))
        if best is None or miss < best[0]:
            best = (miss, offset)
    return (*best, ends) if detail else best


def report(data, name, p):
    l0 = score_loads(data, p, True)
    l1 = score_loads(data, p, False)
    pc = score_pace(data, p)
    v = score_vpu(data, p)
    print(f"{name:28} VIF0 loads {l0[0]:4}/{l0[1]} (start {l0[2]:2})  VIF1 loads {l1[0]:4}/{l1[1]} (start {l1[2]:2})"
          f"  pace {pc[0]:3}/{pc[1]}  vpu-stat {v[0]:4} cycles out (offset {v[1]})")
    sys.stdout.flush()


if __name__ == "__main__":
    data = Data()
    report(data, "today", DEFAULT)
    report(data, "gap 32, room at once", dict(DEFAULT, gap=32, after_room=0, fill=1))
    report(data, "rate 4, gap 17, fill 2", dict(DEFAULT, rate=4, gap=17, after_room=0, fill=2))
