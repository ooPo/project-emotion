"""Where a PS2 puts a non-intra block's coefficients that run far past its 64th: block 0 of a
macroblock is given coefficients at the listed positions (counted on from the block's first,
so 64 is one past the end), flat matrices and a quantiser code of 1, as scripts/ipu-probe's
bdec-overflow does, and the six blocks printed wherever they aren't zero. A case's second
list is the next coded block's own coefficients; its third the coded block pattern. Every command gives up after a counted wait.
usage: past.py [--emulator]"""
import importlib.machinery, importlib.util, pathlib, struct, sys
sys.dont_write_bytecode = True
_l = importlib.machinery.SourceFileLoader("ip", "scripts/ipu-probe"); _s = importlib.util.spec_from_loader("ip", _l)
ip = importlib.util.module_from_spec(_s); _l.exec_module(ip)
ip.RESULTS = pathlib.Path("build/ipu-past"); ip.RESULTS.mkdir(parents=True, exist_ok=True)
CASES = [([0, 64, 127], None), ([0, 64, 128], None), ([8, 72, 136], None), ([0, 40, 104, 136], None),
         ([0, 63, 127, 128], None), ([0, 64, 128, 129], None), ([0, 64, 128, 192], None),
         ([0, 64, 128, 192, 256], None), ([0, 64, 127, 191], None), ([0, 64, 128, 191], None),
         ([0, 64, 128], [0]), ([0, 64, 128], [5]), ([0, 64], [0]), ([0, 63, 127], None),
         ([1, 65, 129], None), ([0, 64, 128, 138], None), ([0, 60, 124, 130], None),
         ([0, 64, 128], [0], 40), ([0, 64, 128], [0], 36), ([0, 64, 128], [0], 34),
         ([0, 64, 128], [0], 33), ([0, 64, 128], None, 16), ([0, 64, 128], None, 4),
         ([0, 64, 128], None, 2), ([0, 64, 128], None, 1), ([0, 64, 128], [0, 64, 128], 48),
         ([0, 64, 128, 192, 256], None, 32), ([0, 64, 128, 192, 255], None, 32),
         ([0, 64, 128, 192, 256, 257], None, 32), ([0], [0, 64, 128, 192, 256], 48)]
def pairs_of(places, first_level):
    pairs, at = [], -1
    for n, place in enumerate(places):
        while place - at - 1 > 63:
            sys.exit(f"{places}: a run past 63")
        pairs.append((place - at - 1, first_level + 4 * n)); at = place
    return pairs
probe = ip.Probe(); flat = bytes([16] * 64)
for first, second, *pattern in CASES:
    pattern = pattern[0] if pattern else 32 if second is None else 48
    stream = ip.mpeg.Bits()
    stream.code(ip.TABLES.patterns[pattern])
    ip.put_coefficients(stream, pairs_of(first, 3), 0, True, False)
    if second is not None:
        ip.put_coefficients(stream, pairs_of(second, 40), 0, True, False)
    ip.run_fixed_bdecs(probe, f"{first} {second} pattern {pattern:06b}", 0, False, stream, [1], flat, flat)
data = probe.data()
if "--emulator" in sys.argv:
    ip.build_probe(); raw = ip.run_in_emulator(data, None, "past")
else:
    raw = ip.run_on_ps2("past", data, "192.168.1.251", False)
for (label, *_), r in zip(probe.commands, ip.parse(raw, probe.commands)):
    if not r["out"]:
        continue
    v = struct.unpack("<384h", bytes(r["out"]))
    print(label, "finished" if r["finished"] else "NEVER", f"ctrl {r['ctrl']:#x} bp {r['bp']:#x}")
    blocks = [[v[(b // 2) * 128 + y * 16 + (b % 2) * 8 + x] for y in range(8) for x in range(8)] for b in range(4)]
    blocks += [list(v[256 + c * 64:320 + c * 64]) for c in range(2)]
    for b, block in enumerate(blocks):
        if any(block):
            flat_value = block[0] if len(set(block)) == 1 else None
            print(f"   block {b}:", f"flat {flat_value}" if flat_value is not None else
                  " / ".join(" ".join(str(x) for x in block[y * 8:y * 8 + 8]) for y in range(8)))
