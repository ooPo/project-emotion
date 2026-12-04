"""Reads the vif-timing-4 suite's answers as counts by cycle: the console's kept ones, and the
emulator's beside them with --emulator.

    python3 experiments/2026-12-04/vif-joint/timing4.py [--emulator]
"""
import gzip, importlib.machinery, pathlib, sys

sys.dont_write_bytecode = True
ROOT = pathlib.Path(__file__).resolve().parents[3]
vp = importlib.machinery.SourceFileLoader("vp", str(ROOT / "scripts/vif-unpack-probe")).load_module()


def series(tests, answers):
    """{(VIF, kind): {cycle: count}} from the loads every other cycle, and {VIF: {cycle: the 12
    loads}} from those in a row."""
    sparse, rows = {}, {}
    for test, (_, memory) in zip(tests, answers):
        if "programs" in test.label:
            continue
        vif, rest = test.label.split(": ", 1)
        seen = lambda i: 0 if memory[i * 4] >> 24 == 0xA5 else memory[i * 4]
        if "every other" in rest:
            kind, first = rest.split(", loaded every other cycle from ")
            shift = 3 if "V4-5" in kind else 0
            for i in range(31):
                sparse.setdefault((vif, kind), {})[int(first) + 2 * i] = seen(16 + i) >> shift
        else:
            cycle = int(rest.rsplit(" ", 1)[1])
            rows.setdefault(vif, {})[cycle] = [seen(i) for i in range(12)]
    return sparse, rows


def show(values):
    return " ".join(f"{v:2}" for v in values)


if __name__ == "__main__":
    tests = vp.vif_timing_4_suite()
    data = vp.data_of(tests)
    ps2 = vp.parse(vp.run_on_ps2("vif-timing-4", data, "", True), len(tests))
    here = None
    if "--emulator" in sys.argv:
        vp.EMULATOR_FLAGS[:] = ["--reference"]
        here = vp.parse(vp.run_in_emulator(data, "timing4"), len(tests))
    sparse, rows = series(tests, ps2)
    mine = series(tests, here) if here else None
    same = total = 0
    for key, counts in sparse.items():
        cycles = sorted(counts)
        print(f"{key[0]} {key[1]}, cycles {cycles[0]} to {cycles[-1]}")
        print("   PS2 ", show(counts[c] for c in cycles))
        if mine:
            print("   here", show(mine[0][key][c] for c in cycles))
            same += sum(counts[c] == mine[0][key][c] for c in cycles); total += len(cycles)
    for vif, table in rows.items():
        print(f"{vif} a V3-32 a quadword, the 8 loads in a row and the 4 after, by the first's cycle")
        for cycle in sorted(table):
            line = f"   {cycle:3}: {show(table[cycle])}"
            if mine:
                line += "   here: " + show(mine[1][vif][cycle])
                same += sum(a == b for a, b in zip(table[cycle], mine[1][vif][cycle])); total += 12
            print(line)
    if mine:
        print(f"{same} of {total} loads as the console's")
