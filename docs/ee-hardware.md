# The EE, measured

What the EE's core does on a real PS2, measured with the probes in `tests/hardware`. See
[discoveries.md](discoveries.md) for how each was found, and [rethinking-time.md](rethinking-time.md)
for why its timing matters to everything else.

## How long its work takes

*Measured* with `scripts/ee-timing` (`tests/hardware/ee_timing.c`) on a SCPH-39001, 2026-11-17.
Each test is a loop of one instruction written 16 times, 4,096 in all, timed with Count, the
fastest of 8 runs. The loop's own three instructions add about 3 cycles a round, which the PS2
column includes (0.19 a cycle at one instruction a cycle); the cost column takes them out where
that's clear. The emulator charges every instruction one cycle, so it reads 1.19 throughout.

**Issue and latency**

| Test | PS2, cycles each | What it shows |
|---|---|---|
| `nop`, and code that fits the instruction cache | 0.63, 0.51 | Two instructions issue a cycle |
| `addu`, independent pairs | 0.56 | Two ALU instructions a cycle |
| `addu`, each on the one before | 1.19 | One a cycle when each waits on the last |
| `mult rd`, each on the one before | 4.06 | MULT's result after 4 cycles |
| `div` then `mflo`, each on the one before | 19.00 (38 a pair) | DIV takes about 37 cycles |
| `add.s`, `mul.s`, each on the one before | 4.06 | The FPU's add and multiply after 4 |
| `madda.s`, each on ACC | 1.06 | Accumulating into ACC goes one a cycle |
| `div.s`, `sqrt.s` | 7.00 | 7 cycles |
| `rsqrt.s` | 13.00 | 13 cycles |
| `sync.p` | 5.13 | 5 cycles; `sync` and `sync.l` with nothing pending, about 1 |
| `jal`, its slot, `jr`, its slot | 1.28 | About 5 cycles for a call and return |
| `mfc0` of Count | 1.31 | About 1 |

**Memory**

| Test | PS2, cycles each | What it shows |
|---|---|---|
| Loads that hit the data cache, each on the one before | 2.19 | A load's result after 2 cycles |
| Loads from the scratchpad, each on the one before | 2.19 | The same as a cache hit |
| Loads that miss, lines in order | 37.18 | A miss costs about 37 cycles |
| Loads that miss, lines 4,160 bytes apart | 51.59 | About 52 when each leaves RDRAM's open page |
| Uncached loads, words or lines | 30.52, 31.19 | About 30 cycles each, wherever they are |
| Uncached-accelerated loads, words in order | 3.59 | A line's worth comes in at once: about 57 cycles for 16 words |
| Stores, cached or to the scratchpad | 1.02 | One a cycle |
| Stores, uncached, words or quadwords | 6.20, 6.18 | About 6 cycles each, once the write buffer fills |
| Stores, uncached-accelerated | 1.55 | |
| Straight-line code that misses the instruction cache | 3.06 | About 49 cycles for each 64-byte line of 16 instructions |

**Registers.** A read, from a loop of reads of one register:

| Register | Cycles |
|---|---|
| INTC's I_STAT, timer 0's count, the DMAC's D_STAT, SIF's SMFLG | 10 |
| GIF_STAT | 16 |
| The GS's CSR | 84 |

So the EE is both faster and slower than one instruction a cycle. Code that hits its caches and
pairs its instructions goes at two a cycle. Everything that waits on a result, a miss, an
uncached access or a register costs several times to many times more: a miss about 37 cycles, a
register 10 to 84.

## What the emulator charges

The emulator still issues one instruction a cycle, and on top of that charges the waits that
don't depend on the caches' contents, as measured above:

| What | Cycles, all told |
|---|---|
| A load from a register: the GS's | 84 |
| the GIF's | 16 |
| any other | 10, as INTC's, the timers', the DMAC's and SIF's |
| A load through kseg1, or a TLB page marked uncached | 30 |
| A load through a page marked uncached-accelerated | 39 for the first word of a 64-byte line, 1 for each after it |
| MFHI, MFLO, MTHI, MTLO after a MULT, MULTU, DIV or DIVU | until 4 cycles after a MULT, 37 after a DIV |

`scripts/ee-timing` matches the console on each of these. A wait is spent before the next
instruction, as the console's pipeline would, so a run never ends partway through one and
an interrupt or the end of a slice falls where it would however the run is cut. The JIT runs
uncached pages, and the moves from HI and LO, through the interpreter, so it charges the same.

Not charged yet: dual issue, the caches (hits, misses and the instruction cache), stores, the
FPU's latencies, and the BIOS ROM's.
