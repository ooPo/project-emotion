# The EE, measured

What the EE's core does on a real PS2, measured with the probes in `tests/hardware`. See
[discoveries.md](discoveries.md) for how each was found, and [rethinking-time.md](rethinking-time.md)
for why its timing matters to everything else.

## How long its work takes

*Measured* with `scripts/ee-timing` (`tests/hardware/ee_timing.c`) on a SCPH-39001, 2026-11-17;
the store misses later that day, and the mixed pairs below on 2026-11-18.
Each test is a loop of one instruction written 16 times, 4,096 in all, timed with Count, the
fastest of 8 runs. The loop's own three instructions add a cycle or more a round, which the PS2
column includes. These first loops each start in the doubleword after a SYNC.P, which is fetched
with the loop's first instruction though it never runs again, and that costs loops that issue one
instruction a cycle 2 to 4 cycles a round more (0.13 to 0.25 an instruction): the loads, SYNC and
MFC0 below read 1.31 where the same loops elsewhere read 1.06.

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
| Stores that miss, lines in order, each with an ADDIU | 20.13 (40 a store) | A store miss waits as a load miss does; these each also write back the dirty line they replace |
| Loads of lines that stores just missed | 2.25 | Hits: a store miss fills its line |
| Loads that miss and replace dirty lines | 54.55 | About 18 cycles more than replacing clean ones (36.62) |
| Straight-line code that misses the instruction cache | 3.06 | About 49 cycles for each 64-byte line of 16 instructions |

**Registers.** A read, from a loop of reads of one register:

| Register | Cycles |
|---|---|
| INTC's I_STAT, timer 0's count, the DMAC's D_STAT, SIF's SMFLG | 10 |
| GIF_STAT | 16 |
| The GS's CSR | 84 |

**Mixed pairs, branches, and memory that doesn't block.** Cycles a round of 16 bodies, with the
loop's own three instructions. "Odd" loops start at 4 mod 8, "even" ones on a doubleword.

| Body | PS2, a round | What it shows |
|---|---|---|
| `lw` and an independent `addu` | 18 | A load and an ALU instruction issue together |
| `mfc0`, or `sync`, and an independent `addu` | 18 | So do MFC0 and SYNC, with ALU work |
| `lw` alone, `sync` alone, `add.s` alone | 17 | One a cycle: two of a kind don't pair |
| a register read, then three independent `addu` | 160 | The ALU work hides inside the read's 10 cycles |
| a register read, two `addu`, then one using the read | 194 | The value comes about 12 cycles after the read issues |
| a register read, then a store that hits | 160 | The store doesn't wait for the bus |
| a register read, then a branch not taken | 160 | Nor does a branch |
| a load that misses, then four `addu` | 595 | All hidden in the miss, the same as the miss alone |
| a store that misses, an `addiu` and two `addu` | 638 (40 a store) | Stores that miss don't block ALU work either |
| a miss, then a hit, then three `addu` each on the one before | 600 | The hit and its users go on under the miss |
| two misses to different lines | 1,189 (74 a pair) | Misses take the bus one at a time |
| `mult`, independent | 35 | One every 2 cycles |
| `mult` then `mult1` | 33 | MULT1 has its own pipe |
| `mult` then `mflo` | 65 | MFLO can issue 3 cycles after MULT, though rd takes 4 |
| `b` to the next word, slot in the next doubleword | 34 | A taken branch costs a cycle more... |
| `b` to the next word, slot in its own doubleword | 19 | ...but not when its slot is beside it |
| `bne` not taken, then its slot | 18 | Branches not taken cost nothing |
| `bnel` not taken, so its slot is skipped | 66, 67 | About 3 cycles more, odd or even |
| 16 `nop`, an even loop and an odd one | 11, 10 | The loop's branch costs a cycle when its slot is in the next doubleword |
| 16 `lw`, even and odd | 17, 17 | ...but not when issue is slower than fetch |
| 16 `lw` after a SYNC.P, odd | 21 | A SYNC.P that doesn't run, fetched with the loop's start, costs 4 here |
| 16 dependent `addu`, odd and even | 17, 19 | Unexplained: the even loop costs 2 more |

So the EE is both faster and slower than one instruction a cycle. Code that hits its caches and
pairs its instructions goes at two a cycle. Everything that waits on a result, a miss, an
uncached access or a register costs several times to many times more: a miss about 37 cycles, a
register 10 to 84.

## What the emulator charges

By default the emulator still issues one instruction a cycle, and on top of that charges the waits
that don't depend on the caches' contents, as measured above:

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

**With `--timed-ee`**, both engines charge by `src/ee/ee_timing.h` instead, which is everything
above:

- Two instructions issue in a cycle when they're of different kinds, or both ALU, and the second's
  operands are ready. Loads, stores, SYNC and MFC0 are one kind; so are MULT and DIV, and the FPU.
- Fetch brings a doubleword a cycle; after a taken branch whose slot is in the next doubleword it
  loses a cycle, and one more after JR or JALR. That only shows when issue keeps up with fetch.
- The instruction cache, 16 KB, and the data cache, 8 KB, both two-way with 64-byte lines, hold
  tags only; a fetch miss costs 41 cycles and holds everything.
- Memory doesn't block. A data miss, an uncached or uncached-accelerated read and a register read
  each hold the bus for their wait, and make their value late: a miss's 37 cycles (52 off RDRAM's
  open page, 18 more to write back a dirty line), a register's 10 and 2 more. The next access that
  needs the bus, or the first use of the value, waits; a hit goes ahead, unless its line is still
  coming in. Uncached stores hold the bus 6 cycles; a store to the uncached-accelerated buffer
  waits 9 when the buffer must go out first, for another line or bytes it already holds.
- MULT and MULT1 each take one every 2 cycles; rd is ready 4 cycles on, LO and HI 3 (37 after a
  DIV). The FPU's latencies are the table's.
- A branch-likely that skips its slot costs 3 cycles more; SYNC.P 4.

`scripts/ee-timing --timed` holds it to the console: of the 97 tests, 80 come within a cycle a
round or 5%, whichever is more. The other 17 are the two effects it leaves out, the SYNC.P
fetched before a loop and the even-aligned chain. With it, the interpreter boots the BIOS to the
browser at about four-fifths of its speed.

The JIT, the playable emulator's (docs/layers.md), charges an estimate from the same rules:
each block's cost is worked out once, as it's compiled, by running its instructions through
`ee_timing.h` with every register ready and every access hitting the caches. So it has dual
issue, fetch by doublewords, the latencies within a block and the taken-branch bubble, but no
cache misses, and no pairing across blocks; what memory, devices and HI and LO wait, the
interpreter's untimed path charges as it runs. Against the console's `ee_timing` answers it's
within 1 cycle a round or 5% on 57 of 97 tests, against the timed interpreter's 86; most of the
rest are misses. It runs as fast as the JIT did untimed. An exact timed JIT was built first
(69c54c9, d81a800), held to the interpreter instruction for instruction, and ran at a quarter
of the speed.

## What the rest would cost games

This was measured with `src/ee/ee_cost_model.h`, an instrument that the timing didn't use,
removed on 2026-11-18 once `ee_timing.h` had replaced it (it's in the history before then, with
`scripts/ee-cost-model`). It came before the mixed pairs above: it makes every wait block, so
its misses cost games more than the console's do, which carry on past them. The figures below
overstate misses for that reason; measuring scenes again with the timed interpreter, as the
reference runs, is open. It sends the instructions
the interpreter runs through what the tables above describe: a 16 KB instruction cache and an 8 KB
data cache, both two-way with 64-byte lines; RDRAM's open page; and an in-order scoreboard that
issues two instructions a cycle where they don't depend on each other, with the measured
latencies, a bubble after a jump (two after JR and JALR), and the waits the emulator already
charges. `scripts/ee-cost-model check` held it to `ee_timing`: it comes within 15% of the console
on every test but the uncached-accelerated ones, including dual issue (0.59 against 0.56),
calls (1.30 against 1.28), code that misses the instruction cache (3.07 against 3.06), and store
misses, which fill their line and wait as load misses do, with a dirty line's write-back on top.
It follows CACHE instructions, so FlushCache empties it as it does the console's.

Over each benchmark scene (20 seconds of the game, run through the interpreter), against the
EE's busy cycles as charged now (one an instruction and the measured waits, without the idle
loops the emulator skips):

| Scene | Now | Model | Ratio | Dual issue | Dependencies | Jumps | I-cache misses | D-cache misses, loads and stores |
|---|---|---|---|---|---|---|---|---|
| Sonic | 2.45 G | 2.40 G | 0.98 | -36% | +5% | +8% | +7% | +9% |
| TTT, a fight | 8.51 G | 10.20 G | 1.20 | -26% | +14% | +21% | +2% | +3% |
| FFX, the film | 2.04 G | 2.51 G | 1.23 | -35% | +4% | +7% | +3% | +44% |
| SotC, the opening | 5.87 G | 7.61 G | 1.30 | -23% | +8% | +12% | +7% | +20% |
| FFX, the ruins | 2.52 G | 4.27 G | 1.70 | -29% | +13% | +10% | +6% | +74% |
| GT4, a race | 1.74 G | 3.58 G | 2.06 | -29% | +18% | +11% | +51% | +56% |
| Katamari, the first level | 0.82 G | 1.80 G | 2.19 | -25% | +23% | +10% | +10% | +108% |
| Disgaea, a battle | 1.24 G | 2.80 G | 2.26 | -24% | +13% | +9% | +18% | +128% |

So games' EE code mostly runs too fast here: six of the eight would take a fifth to more than
twice as many cycles on the console. Data cache misses cost most, stores' as much as loads' in
Katamari and Disgaea, and GT4's code misses the instruction cache as much again; dual issue takes
back a quarter to a third everywhere, so it has to come with them. Katamari, GT4, FFX and Disgaea
idle for most of each frame, so on the console their EE would finish its work later, not drop
frames; SotC and TTT spin rather than idle, so their figures say little about frame time.
