"""Pairs each block the BDEC suites decode with the PS2's samples for it, into build/ipu-blocks.pkl.

Needs an emulator built with the temporary PS2EMU_IPU_DUMP hook (experiments/2026-11-28), which
writes each decoded block's coefficients; rows are (suite, coefficients, the PS2's 64 samples, the
emulator's 64 values before wrapping), every block in raster order."""
import importlib.machinery, importlib.util, sys, os, pickle, struct, pathlib, concurrent.futures
os.environ.setdefault("PS2EMU_BUILD", "dev")
sys.dont_write_bytecode = True
l = importlib.machinery.SourceFileLoader("ip", "scripts/ipu-probe"); s = importlib.util.spec_from_loader("ip", l)
ip = importlib.util.module_from_spec(s); l.exec_module(ip)
ip.EMULATOR_FLAGS[:] = ["--reference"]
NAMES = ["bdec-intra", "bdec-intra-big", "bdec-non-intra", "bdec-non-intra-big", "bdec-mpeg1",
         "bdec-mpeg1-non-intra", "bdec-edges", "bdec-range", "bdec-pairs", "bdec-pairs-random"]
def wrapclip(v): return max(-256, min(255, ((v + 512) & 1023) - 512))
def positions(index, field):
    """Where block `index`'s 64 samples sit in a macroblock's 384."""
    if index >= 4:
        return [256 + (index - 4) * 64 + i for i in range(64)]
    left, top, stride = (index & 1) * 8, (index >> 1) if field else (index >> 1) * 8, 2 if field else 1
    return [(top + y * stride) * 16 + left + x for y in range(8) for x in range(8)]
def gather(name):
    probe = ip.SUITES[name](); data = probe.data()
    dump = ip.WORK / f"blocks-{name}.dump"; dump.unlink(missing_ok=True)
    os.environ["PS2EMU_IPU_DUMP"] = str(dump)
    ps2 = ip.parse(ip.run_on_ps2(name, data, None, True), probe.commands)
    emu = ip.parse(ip.run_in_emulator(data, None, "blocks-" + name), probe.commands)
    raw = dump.read_bytes() if dump.exists() else b""
    groups, last = [], 99
    for at in range(0, len(raw), 520):
        index, field = struct.unpack_from("<2I", raw, at)
        freq = struct.unpack_from("<64i", raw, at + 8); pix = struct.unpack_from("<64i", raw, at + 264)
        if index <= last: groups.append([])
        groups[-1].append((index, field, freq, pix)); last = index
    rows, g, paired = [], 0, 0
    for (label, word, _, kind), a, b in zip(probe.commands, ps2, emu):
        if kind != "raw16" or len(b["out"]) < 768: continue
        eo, po = ip.values(kind, b["out"]), ip.values(kind, a["out"])
        for look in range(g, min(g + 4, len(groups))):
            if all(wrapclip(p) == eo[q] for index, field, freq, pix in groups[look]
                   for p, q in zip(pix, positions(index, field))):
                for index, field, freq, pix in groups[look]:
                    where = positions(index, field)
                    rows.append((name, freq, tuple(po[q] for q in where), pix))
                g = look + 1; paired += 1
                break
    return name, rows, paired, len(groups)
if __name__ == "__main__":
    out = []
    for name in NAMES:   # One at a time: the dump's path is in the environment
        name, rows, paired, groups = gather(name)
        print(name, len(rows), "blocks from", paired, "commands of", groups, "decoded")
        out += rows
    pickle.dump(out, open("build/ipu-blocks.pkl", "wb"))
