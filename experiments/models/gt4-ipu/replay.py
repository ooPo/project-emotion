#!/usr/bin/env python3
"""Replays a window of Gran Turismo 4's IPU work on the console and in the emulator, command by
command. Game data: everything stays in build/gt4-ipu, never in the repository."""
import importlib.machinery, pathlib, shutil, sys
ROOT = pathlib.Path(__file__).resolve().parents[3]
HERE = ROOT / "build/gt4-ipu"
m = importlib.machinery.SourceFileLoader("ipu", str(ROOT / "scripts/ipu-probe")).load_module()

matrices, stream, commands = [], bytearray(), []
for line in (HERE / "window.txt").read_text().splitlines():
    kind, *rest = line.split()
    if kind == "ipu-iq":
        matrices.append(bytes(int(b, 16) for b in rest))
    elif kind == "ipu-qw":
        for w in rest:
            stream += int(w, 16).to_bytes(4, "little")
    elif kind == "ipu-cmd":
        commands.append((int(rest[0], 16), int(rest[1], 16)))

probe = m.Probe()
probe.reset()
probe.control(commands[0][1])
probe.feed(matrices[0] + matrices[1] + bytes(stream) + bytes(64))
probe.command("SETIQ intra", m.SETIQ << 28)
probe.command("SETIQ non-intra", m.SETIQ << 28 | 1 << 27)
# The window starts at a BCLR, which empties the input; the replay feeds the stream fresh, so the
# BCLR's skip of FB bits is an FDEC's instead, which skips without taking anything.
if commands[0][0] & 0x7F:
    probe.command("the BCLR's skip, as an FDEC", m.FDEC << 28 | (commands[0][0] & 0x7F))
for n, (word, control) in enumerate(commands[1:], 1):
    out = m.MACROBLOCK_OUT_QWC if word >> 28 == m.BDEC else 0
    probe.command(f"{n} {word:08x}", word, out, "raw16" if out else "none")
data = probe.data()
offline = "--offline" in sys.argv
name = "gt4-replay"
saved = [m.RESULTS / f"ipu-{name}.in.gz", m.RESULTS / f"ipu-{name}.out.gz"]
kept = [HERE / p.name for p in saved]
if offline:
    for k, s in zip(kept, saved):
        shutil.copy(k, s)
import gzip, subprocess
try:
    if offline:
        ps2 = m.parse(m.run_on_ps2(name, data, "192.168.1.251", True), probe.commands)
    else:
        # As run_on_ps2, with time for tens of thousands of commands.
        m.build_probe()
        (m.WORK / "probe.in").write_bytes(data)
        (m.WORK / "probe.out").unlink(missing_ok=True)
        subprocess.run([ROOT / "scripts/ps2link", "--reset", "--host", "192.168.1.251", "--root",
                        m.WORK, "--marker", "ipu_probe finished", "--timeout", "900",
                        "ipu_probe.elf"], check=False)
        output = (m.WORK / "probe.out").read_bytes()
        saved[0].write_bytes(gzip.compress(data, mtime=0))
        saved[1].write_bytes(gzip.compress(output, mtime=0))
        (m.WORK / "probe.in").unlink()
        (m.WORK / "probe.out").unlink()
        ps2 = m.parse(output, probe.commands)
finally:
    for k, s in zip(kept, saved):
        if s.exists():
            shutil.move(s, k)  # Game data: out of tests/hardware/results at once
emulated = m.parse(m.run_in_emulator(data, name=name), probe.commands)
m.compare(name, probe.commands, ps2, emulated, 4)

# Which fields part, and where first.
first = {}
for i, ((label, word, _, kind), a, b) in enumerate(zip(probe.commands, ps2, emulated)):
    for field in m.compared_fields(word, False, kind):
        x, y = m.masked(field, a[field], False), m.masked(field, b[field], False)
        if field == "ctrl":
            for name, mask in [("ctrl CBP", 0x3F00), ("ctrl ECD", 1 << 14), ("ctrl SCD", 1 << 15),
                               ("ctrl busy", 1 << 31), ("ctrl other", ~0x3F00 & ~0xC000 & ~(1 << 31) & ~0xFF)]:
                if (x ^ y) & mask:
                    first.setdefault(name, (i, label, hex(a[field]), hex(b[field])))
        elif x != y:
            first.setdefault(field, (i, label, hex(a[field]), hex(b[field])))
    if a["out"] != b["out"]:
        first.setdefault("output", (i, label))
for k, v in sorted(first.items(), key=lambda kv: kv[1][0]):
    print(f"first {k:12} at {v}")
last = len(probe.commands) - 1
print("last command:", probe.commands[last][0], "PS2 ctrl", hex(ps2[last]["ctrl"]), "here", hex(emulated[last]["ctrl"]))

# The last BDEC's macroblock: its bits, from where the command before left the stream.
start = ps2[last - 1]["position"]
bits = "".join(f"{b:08b}" for b in (matrices[0] + matrices[1] + bytes(stream)))
print("starts at bit", start, "of the fed data; PS2 stopped at", ps2[last]["position"], "here at", emulated[last]["position"])
print(bits[start:start + 260])
