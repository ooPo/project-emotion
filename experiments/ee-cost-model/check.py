import sys, re, gzip, collections
S = sys.argv[1]
syms = []
for line in open(f"{S}/syms.txt"):
    parts = line.split()
    if len(parts) == 3 and parts[1] in "tT":
        syms.append((int(parts[0], 16), parts[2]))
syms.sort()
def func(pc):
    lo = None
    for a, n in syms:
        if a <= pc: lo = n
        else: break
    return lo
# Pair reads of Count inside the same test function: start then end.
reads = collections.defaultdict(list)
cache = {}
last = {}
for line in open(f"{S}/counts.txt" if len(sys.argv) < 3 else sys.argv[2]):
    m = re.match(r"count (\w+) model (\d+) emulator (\d+)", line)
    pc = int(m[1], 16)
    if pc >= 0x80000000: continue
    f = cache.get(pc) or cache.setdefault(pc, func(pc))
    if f in last:
        a = last.pop(f)
        reads[f].append((int(m[2]) - a[0], (int(m[3]) - a[1]) & 0xffffffff))
    else:
        last[f] = (int(m[2]), int(m[3]))
# The PS2's answers, and which function each test ran in.
ps2 = {}
for line in gzip.decompress(open("tests/hardware/results/ee-timing.out.gz","rb").read()).decode().splitlines():
    w = line.split("ee_timing: ",1)[-1].split()
    if len(w)==3 and w[1].isdigit(): ps2[w[0]] = (int(w[1]), int(w[2]))
order = ["nop","addu-chain","addu-pairs","mult-chain","div-mflo-chain","mfc0-count","sync","sync.p","sync.l","add.s-chain","mul.s-chain","madda.s-chain","div.s-chain","sqrt.s-chain","rsqrt.s-chain","call","load-hit-chain","load-hit-same","load-miss-lines","load-miss-scattered","load-uncached-words","load-uncached-lines","load-accelerated-words","load-scratchpad","store-cached","store-uncached","store-accelerated","store-scratchpad","store-quad-uncached","read-i-stat","read-t0-count","read-d-stat","read-smflg","read-gif-stat","read-gs-csr"]
funcs = {"nop":"t_nop","addu-chain":"t_addu_chain","addu-pairs":"t_addu_pairs","mult-chain":"t_mult_chain","div-mflo-chain":"t_div_chain","mfc0-count":"t_mfc0_count","sync":"t_sync","sync.p":"t_sync_p","sync.l":"t_sync_l","add.s-chain":"t_add_s_chain","mul.s-chain":"t_mul_s_chain","madda.s-chain":"t_madda_s_chain","div.s-chain":"t_div_s_chain","sqrt.s-chain":"t_sqrt_s_chain","rsqrt.s-chain":"t_rsqrt_s_chain","call":"t_call"}
funcs["load-hit-chain"]="t_load_chain"
for t in ["load-miss-lines","load-miss-scattered","load-uncached-words","load-uncached-lines","load-accelerated-words","load-scratchpad"]: funcs[t]="run_cold.constprop.0"
for t in ["load-hit-same","read-i-stat","read-t0-count","read-d-stat","read-smflg","read-gif-stat","read-gs-csr"]: funcs[t]="t_load_same"
for t in ["store-cached","store-uncached","store-accelerated","store-scratchpad"]: funcs[t]="t_store_run"
funcs["store-quad-uncached"]="t_store_quad"
# Tests that share a function run in order, 8 runs each.
taken = collections.Counter()
print(f"{'test':24}{'PS2':>8}{'model':>8}{'emu':>8}")
for t in order:
    f = funcs[t]
    runs = reads.get(f, [])
    i = taken[f]; taken[f] += 8
    chunk = runs[i:i+8]
    if not chunk or t not in ps2: print(t, "missing"); continue
    n = ps2[t][0]
    model = min(c[0] for c in chunk) / n
    emu = min(c[1] for c in chunk) / n
    theirs = ps2[t][1] / n
    mark = "" if abs(model - theirs) <= max(0.15, 0.15*theirs) else "   off"
    print(f"{t:24}{theirs:8.2f}{model:8.2f}{emu:8.2f}{mark}")
