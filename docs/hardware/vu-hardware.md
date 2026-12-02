# The vector units

What a PlayStation 2's two vector units do that the VU User's Manual leaves out or that's easy
to get wrong: how VU0 and VU1 are reached, how a pair runs, their arithmetic, when results
become visible, how waits and data hazards stall, the random number generator, and the EFU's
results. It's written for anyone writing microcode or an emulator who needs more than the manual
says, or than other emulators' tables assume, and it's the one place this project keeps what it
knows about the VUs: [discoveries.md](../discoveries.md) only tells the story of the surprises, and
links here. The VIFs that feed them are in [vif-hardware.md](vif-hardware.md).

Each fact says how it's known:

- **Measured:** on a console, by `scripts/vu-probe` or another probe in `tests/hardware`.
- **Manual:** stated in the VU User's Manual.
- **Observed:** in the BIOS's or a game's code, or in what they do on the emulator.

The timing was measured on VU1, and then on VU0 with the same programs (`vu-probe`'s `vu0-`
suites), which time the same but for two things: see [VU0](#vu0).

## How it's measured

Everything here was measured on one console, a SCPH-30001 ([which one, exactly](README.md#the-console)), a networked PS2 running ps2link. The data is in
`tests/hardware/results`, as `vu-*.cmd.gz` and `vu-*.out.gz`, and `scripts/vu-probe` repeats every
measurement; `--offline` compares the emulator with the saved answers.

1. **Programs.** `scripts/vu-probe` encodes microprograms, each a few dozen pairs ending with the
   E bit, with the data each starts with, into `probe.cmd`. A program stores what it sees to data
   memory: a register after an instruction that reads Q, P or the flags, or a run of random
   numbers. Programs that probe a latency come in sets, the same but for N empty pairs between
   an instruction and what reads its result, for N from 0 up.
2. **The console.** `tests/hardware/vu_probe.c` runs on the PS2. For each program it resets VU1
   through FBRST, writes micro memory and data memory from the EE, starts VU1 with CTC2 to CMSAR1,
   and polls VPU_STAT until VU1 stops, timing that with COUNT. It writes the cycles and all of data
   memory to `host:probe.out`.
3. **The emulator.** `vu-replay` runs the same programs on the emulator's VU1 alone, with the
   interpreter or its own `--jit`, and reports its own count of cycles, pairs and stalls.

VPU_STAT shows VU1 busy a moment after the start, so the console waits to see it busy before
waiting for it to stop. Without that, it read data memory while long programs were still
running. Timed programs start with 64 empty pairs, so that VU1 is always seen running, and repeat
the instructions being timed 32 times; the count includes a few cycles of the EE's polling, so
rounds are reported to within a fraction of a cycle.

## The units

- **VU0 and VU1 differ in their memory and how they're fed.** *Manual.* VU0 has 4 KB of micro
  memory and 4 KB of data memory, VU1 16 KB of each. VU1 has the EFU and XGKICK to the GIF.
  VIF0 feeds VU0 and VIF1 feeds VU1, and the EE drives VU0 directly too, as COP2.
- **VU0's data memory has a window onto VU1's registers** at `0x4000` to `0x43FF`, counted in
  quadwords from `0x400`. *Observed, manual.* The kernel resets VU1 that way: it loads VI1 with
  `0x421` and stores to it with VISWR in macro mode, which reaches VU1's VI01.
- **A macro instruction is its microprogram form's upper instruction.** *Observed* with the
  assembler: their low 11 bits match, so one implementation can serve both.
- **COP2 transfers with the I bit, and macro instructions, wait for VU0's microprogram.**
  *Manual, observed.* QMFC2.I, QMTC2.I, CFC2.I and CTC2.I wait for a microprogram VCALLMS started
  to end, and so does every macro instruction. Games depend on it: Gran Turismo 4 loads a vertex
  with QMTC2.I, starts the program with VCALLMS, and reads the last result with QMFC2.I on the
  next pass.
- **VPU_STAT's bit 0 shows VU0 busy, and bit 7 VIF0 working.** *Measured* with
  `scripts/vpu-stat-probe`; see [vif-hardware.md](vif-hardware.md) for bit 7. A 512-pair program
  shows busy for 515 cycles after VCALLMS, 466 after an MSCAL alone, and 342 after an UNPACK and
  an MSCAL through VIF0, which isn't explained.

## Pairs

*Manual.* A pair's upper and lower instructions run in parallel: each reads registers as they
were before the pair, and when both write one register, the upper's result wins. Beside a DIV,
the upper instruction still reads the old Q. An interpreter has to fake that, holding the lower instruction's float result back until the upper has written.

## Arithmetic

- **The floats are the FPU's,** with no NaN, infinity or denormal (see
  [ee-hardware.md](ee-hardware.md#floating-point)), rounding toward zero.
- **`OPMULA` and `OPMSUB` take their operands in opposite orders.** *Manual.* The cross product is
  `OPMULA ACC, a, b`, then `OPMSUB r, b, a`; the same order in both gives zero.
- **A `MADD`'s multiply reaches only the sticky flags.** *Manual.* The addition's result sets the
  status and MAC flags.
- **A sum that underflows keeps its fraction, and a product can be a step low.** *Measured*
  (2026-12-02, VU1's ADD and MUL beside the FPU's over the same operands;
  [ee-hardware.md](ee-hardware.md#floating-point) has both). The sum has an exponent of 0, so
  Z and U are set, with the normalised fraction still in the register. MUL with 1.0 as its
  first operand gave one step under the second in 398 of 400.

## When results become visible

A gap of N means N empty pairs between the instruction and the one that reads its result. Each
pair is a cycle when nothing stalls.

| Instruction | Latency | First gap that sees the new value |
|---|---|---|
| DIV, SQRT | 7 | 6 |
| RSQRT | 13 | 12 |
| ESADD | 11 | 10 |
| ESUM, ESQRT, ERCPR | 12 | 11 |
| ERSADD, ELENG, ERSQRT | 18 | 17 |
| ERLENG | 24 | 23 |
| ESIN | 29 | 28 |
| EEXP | 44 | 43 |
| EATAN, EATANxy, EATANxz | 54 | 53 |

Q is read here by ADDq in the upper instruction, and P by MFP. These agree with the tables other
emulators use, which had nothing behind them here but those tables.

**Flags.** The MAC flags, the status flags and the clipping flags written by an instruction are
seen by FMAND, FSAND and FCGET from a gap of 3 on: four cycles after it. With a gap of 0, 1 or 2,
the tests see the flags from before. The delay is counted in cycles, not in pairs. *Measured*
(`scripts/vu-probe --only flags-after-wait`, 2026-12-02): with a pair between that waits for a
division, a WAITQ or a second DIV, a test straight after the wait sees the new flags whenever four
cycles have passed, however few pairs have. In 864 rounds over the three flags, waits of 1 to 11
cycles and 0 to 5 pairs between, the old flags show in 30, each with fewer than four cycles gone.

## Waiting

| Round, repeated | Cycles a round |
|---|---|
| DIV, WAITQ | 8 |
| RSQRT, WAITQ | 14 |
| DIV, then an empty pair | 7 |
| DIV, then ADDq | 7 |
| ERCPR, WAITP | 12 |
| ESADD, WAITP | 11 |
| ESIN, WAITP | 29 |
| EATAN, WAITP | 54 |
| ERCPR, then an empty pair | 11 |
| ERCPR, then MFP | 11 |

- WAITQ lets go on the cycle Q becomes visible: DIV and WAITQ take the latency and one more.
- WAITP lets go one cycle sooner: an EFU instruction and WAITP take exactly the latency, though
  MFP sees the new P only from the latency on, as above. So does a new EFU instruction waiting for
  the last.
- A new division waits for the last one. Reading Q doesn't wait: ADDq takes the old Q.

## Data hazards

| Round, repeated | Cycles a round |
|---|---|
| ADD to a register not read again | 1 |
| ADD VF1, VF1, VF1: each reads the last's result | 4 |
| The same with 1, 2 or 3 empty pairs after each | 4 |
| LQ to a register, then an ADD reading it | 5 |
| ADD to a register, then SQ of it | 5 |

An arithmetic result, and a loaded quadword, can be read four cycles after the instruction that
makes it; an instruction reading it sooner, a store included, stalls until then. Empty pairs in
between count towards the four.

Which reads wait for which writes, each round of two pairs, the second reading what the first
wrote unless said otherwise:

| First, then second | Cycles a round | Stalls |
|---|---|---|
| ADD to VF4 and to VF5, from VF1 | 2 | No |
| ADD.x VF4, then ADD.y reading VF4 | 2 | No: different fields |
| ADD.x VF4, then ADD.x reading VF4 | 5 | Yes |
| ADD.x VF4, then ADD.xyzw reading VF4 | 5 | Yes |
| ADD.x VF4, then ADDy with VF4.y broadcast | 2 | No: a broadcast reads one field |
| ADD.x VF4, then ADDx with VF4.x broadcast | 5 | Yes |
| ADD to VF4, then ADD to VF4 again | 2 | No: writing twice doesn't wait |
| ADDA, then MADDA | 2 | No |
| MADDA after MADDA, one a round | 1 | No: ACC doesn't wait |
| ADDA, then MADD to VF4 | 2 | No |
| MOVE to VF4, then ADD reading it | 5 | Yes |
| ADD to VF4, then MOVE from it | 5 | Yes |
| MFIR to VF4, then ADD reading it | 5 | Yes |
| ADD to VF4, then MTIR from it | 5 | Yes |
| LQ to VF4, then SQ of it | 5 | Yes |
| IADD to VI2, then IADD reading it | 2 | No |
| ILW to VI2, then IADD reading it | 5 | Yes |
| MTIR to VI2, then IADD reading it | 2 | No |
| MOVE from VF2 beside ADD to VF2, repeated | 4 | Yes, round to round |
| MFP, RGET or RNEXT to VF4, then ADD reading it | 5 | Yes |
| ILW to VI2, IADDIU over VI2, then IADD reading it, a round of three | 5 | Yes: the load still |
| ILW to VI2, then IADDIU or LQ reading it | 5 | Yes |

So the stall is per field of a float register, for every unit that writes or reads one: the
FMACs, LQ, MOVE, MFIR, SQ, MOVE's source and MTIR's. The accumulator doesn't wait, and nor do the
integer unit's results, except a load's: ILW's takes four cycles like LQ's.

## VU0

`vu-probe`'s `vu0-` suites run VU1's timing programs on VU0, started from the EE with CMSAR0 and
VCALLMSR, and polled through VPU_STAT's bit 0. *Measured:*

- **Q's latencies, the flags' four-cycle delay, the random numbers, and the stalls of a dependent
  chain, a load and a store are VU1's.**
- **VU0 has no EFU:** ERCPR, ESADD, ESIN and EATAN take no time there, and WAITP and MFP don't
  wait for them. What P holds after one isn't measured.
- **A round costs on VU0 what it costs on VU1.** `lengths` and `vu0-lengths` run four kinds of
  round at every count from 0 to 63 (2026-12-02): an empty pair and an ADD nothing reads cost 1
  cycle, two independent ADDs 2, a dependent ADD 4, on both units, exactly.
- **The EE's polling is in every such count, and it's tens of cycles.** A program's measured
  time isn't a line in its length: it's a line plus a part that takes one of two values some
  50 cycles apart, by where the program ends in a pattern that repeats every 10 cycles on VU0
  (six lengths low, four high) and every 11 on VU1. Why the poll sees the end late for some
  phases isn't known. Until this was seen, the 46 cycles that some of `vu0-hazards`' programs
  took over VU1's were read as a cost of VU0's: they are this, the suite's 32 rounds falling on
  the other value. So a single program's time is good to about 60 cycles, and a round's cost
  is to be read from several lengths, a whole number of repeats apart, as `lengths` does.

### The control registers, by CFC2 and CTC2

*Measured* (`scripts/fpu-probe --set vu0-control`, 2026-12-02, 227 results, the same on a
second run).

| Register | Keeps | |
|---|---|---|
| 16, status | `0xFC0` | The six sticky flags; the six below them are the flags' own |
| 17, MAC | nothing | |
| 18, clipping | `0xFFFFFF` | |
| 19 | nothing | Reads `0x2E20`, as the FPU's FCR0 does on this console |
| 20, R | `0x7FFFFF` | |
| 21 and 22, I and Q | everything | |
| 23 | nothing | Reads 0 |
| 24 to 27 | | Registers 28 to 31 over again |
| 28, FBRST | `0xC0C` | |
| 29, VPU_STAT | nothing | |
| 30, and 26, TPC | nothing | |
| 31, and 27, CMSAR | `0xFFFF` | One address for both numbers |

- **Registers 24 to 27 are 28 to 31.** A write to 24 is a write to FBRST, resets and breaks
  and all, and 25 reads VPU_STAT. The manual has TPC at 26 and CMSAR0 at 27, and leaves 30
  reserved: 30 reads as 26 does, and 27 and 31 read the same address. A write to 31 starts
  VU1 there; one to 27 only sets it.
- **A reset through FBRST clears that VU's two enable bits,** those written in the same
  write too, but not at once. FBRST reads what was written, `0xC0C` of all ones, by any
  CFC2 in the write's pair of instructions or the next two pairs, and the enables of the
  VU that was reset read 0 from the third pair on: five instructions later still set and
  six cleared when the CTC2 is on an 8-byte boundary, four and five when it is a word past
  one. A VNOP among those instructions counts as any other. A wait can cut it short, and
  not every wait does: with a DIV and the MFLO that waits 37 cycles for it between the two,
  the read still shows them set, and the one time that read's code wasn't in the instruction
  cache it showed them cleared, as ps2autotests' console does two instructions after its
  write, on code run for the first time. Each VU's reset clears its own two bits and leaves
  the other's.
- **A forced break shows in VPU_STAT,** bits 3 and 11, with the VUs idle, until a reset.
- **TPC changes when VU0 is reset or broken,** to a value that differs from run to run, and
  no write moves it.
- ***In the emulator,*** all of this but two things: a forced break doesn't stop a program
  that's running, and TPC stays where the last program left it. The late clear goes by the
  reading instruction's address, five or four instructions past the write, and by no more
  than 40 cycles between them, which lies between the wait that kept the bits (37) and the
  two cache misses that didn't (43 and 79, as the reference counts them). The playable
  emulator doesn't count cache misses, so it reads the bits set after one.

## Integer loads with several fields

ILW and ILWR load a 16-bit integer from one field of a quadword, which DEST is meant to name. With
several fields named, the manual doesn't say. A PS2 (*measured*, `integer-loads` and
`integer-loads-2`: every DEST, into the register holding the address and into another, over a
pattern of addresses and over random fields):

- **ORs the low halves of the x, y and z fields named,** and takes w only when it's named alone:
  `.xw` gives x, `.zw` z, `.yzw` y | z, and `.xyzw` x | y | z. This fits all 168 cases; ORing
  every field named, w included, fits 78 of the 120 random ones.
- **Reads the address once,** before the load: ILWR into the register that holds its address
  gives the same as into any other, so one field's load doesn't move the next's address.
- ILW and ILWR do the same.

## Random numbers

RINIT, then RNEXT after RNEXT, from four seeds, give 23-bit sequences on the console that this generator gives too: R shifts left by one, taking in bit 4 exclusive-or bit 22. Those taps
had come from memory of another emulator; they're confirmed.

## The EFU's results

Measured with `vu-probe`'s `values-` suites: each EFU instruction over 480 inputs
across its range, every result stored. The EFU had been modelled with the host's IEEE
arithmetic.

- **Sums are PS2 arithmetic, rounding toward zero.** ESADD, as x·x + y·y + z·z added in that
  order, and ESUM, x + y + z + w, match in all 480 results each, where the host's were 1 to 3
  in the last place out in most.
- **ESIN is the manual's series,** S1·x + S2·x³ + S3·x⁵ + S4·x⁷ + S5·x⁹ with the manual's
  coefficients, each power the last times x², the terms added from the lowest, in PS2
  arithmetic: all 480. Nested products (Horner's form) or the host's arithmetic get fewer
  than half.
- **Which operand of a product comes first shows, and the EFU's results say which.** A PS2's
  multiplier loses a little by its second operand's bits ([ee-hardware.md](ee-hardware.md#floating-point)),
  so x × 1.0 is x and 1.0 × x mostly a step under. *Measured:* every multiplying instruction
  of the VU takes VF[ft], its broadcast lane, Q or I as the second (`vu-probe`'s `mul-orders`:
  MUL, MULbc, MULq, MULi, MULA, MADD, MADDbc, MADDq, MSUB, OPMULA and MULAq, 24 values of x
  each way round). Inside the EFU, tried each way against a console's results
  (`experiments/2026-12-02/multiplier`): a step up is the power times the lower power, so
  x³ is x² × x in ESIN and EATAN; ESIN's and EEXP's first terms are the power times the
  coefficient, x × S1 and x × E1; EATAN's first two terms are the coefficient times the
  power and its last the power times the coefficient. The other terms' orders don't show in
  the results kept.
- **EEXP is the manual's series with the one added before its last term,**
  1 / (1 + E1·x + … + E6·x⁶)⁴: the terms from E1·x to E5·x⁵, each power the last times x,
  then the 1, then E6·x⁶ last of all; the sum squared twice, and the divider's reciprocal.
  *Measured* on 6,000 inputs asked on 2026-12-02. A step of the sum moves the result about four
  steps, so a result says what the console's sum was: 5,788 of them pick one out, and of
  every way of adding the seven parts in pairs, 10,395 of them, that order alone gives nearly
  all, 5,779 (`experiments/2026-12-02/efu/eexp-trees.cpp`). With the 1 added after all six
  terms, the first reading, 617 sums are a step high. The manual's constants are the
  console's: none a step either side does better. With the multiplier's rows modelled and
  each term the power times its coefficient, 5,993 of the 6,000 results are this sum's
  reciprocal, cut or a step more; the divider's fit then gets 5,796 of them right.
- **Divisions and roots are the divider's,** the unit DIV, SQRT and RSQRT use, with its rounding
  ("The divider", below): ERCPR gives what DIV gives for 1/x, ESQRT what SQRT gives and ERSQRT
  what RSQRT gives, in 4,000 inputs each without one difference, and the times agree, each the
  divider's own plus 5 cycles (ERSADD is ESADD's 11 and DIV's 7, ELENG ESADD's and SQRT's 7,
  ERLENG ESADD's and RSQRT's 13).
- **EATAN is the manual's series, with π/4 a step lower, added before the last term.**
  π/4 + T1·t + … + T8·t¹⁵ with t = (x − 1)/(x + 1), and for EATANxy and EATANxz
  t = (y − x)/(y + x), the same engine. Each power is the last times t², and the parts are
  added in PS2 arithmetic as EEXP's are: the terms from the lowest to the seventh, then π/4,
  then the eighth term last. The constants are the manual's except π/4: a PS2 holds
  `0x3F490FDA`, the value cut, where the manual prints `0x3F490FDB`, rounded; EATAN(1), where
  t is 0, gives it. Below x = 1 the series cancels against π/4 and the result is the true
  arctangent only to a step or two of π/4's own last place, thousands of steps of a small
  result: that error is what showed the formula, and rules out any other reduction of the
  argument.
  *Measured* with EATANxy at y = 1 + t and x = 1 − t, which sets t exactly
  (`experiments/models/eatan-grid.py`), 2,075 values of t. Of every order of adding the nine
  parts one at a time, 181,440 of them, π/4 before the eighth term gives the most, 1,892
  (`experiments/2026-12-02/efu/eatan-chains.cpp`) with products exact. With the multiplier's
  rows modelled and each product the right way round, it's 2,074 of 2,075
  (`experiments/2026-12-02/multiplier/efu-each.cpp`): one choice of the 32,768.
  With π/4 added after all eight terms, the reading until 2026-12-02, the results near
  t = −1 looked as if a PS2 kept more of the sum than a float; it doesn't.
- **What's left of EATAN** at t set exactly is one result: EATAN's at t = −1, 230 × 2^-31
  where this gives 231. In the kept suites, where t comes from the divider, 3, 1 and 6 of 480
  differ.

## The divider

Measured with `experiments/models/efu_ask.py`, which asks a console for DIV, SQRT,
RSQRT or an EFU instruction over any list of inputs, 20,000 to a run. A PS2 doesn't truncate these, as it does sums and products: of random inputs, DIV differs from the
truncated quotient in half, SQRT in a quarter and RSQRT in half (`values-div`, `values-sqrt`,
`values-rsqrt`).

- **It depends on the mantissas alone,** the same at every exponent.
- **A quotient that's exact is given exactly,** as is anything over 1 or over itself.
- **Otherwise it's the quotient cut to 24 fraction bits, or one more in the last of them.** Taking
  the quotient of the mantissas, between a half and 2, to 24 bits after the point: the divider
  gives that, cut, or that plus one, and no other width or rounding constant leaves every one of
  20,000 results either the floor or the floor plus one (`efu-divider-width.py`). A quotient
  below 1 uses all 24 bits, so its result is the nearer neighbour or the other; one from 1 up
  drops the last bit, so it rounds up only from a half of its last place, and mostly from three
  quarters. That's a divider that makes its quotient a digit at a time, with digits that can be
  negative, and never puts right the last one: the plus one is a final remainder left negative.
- **Which of the two is settled in the last few steps.** With N a little more than D, N = D + k,
  the plus one comes or goes at sharp values of the divisor (`efu-divider-tails.py`): for k of 1
  up to a divisor of 1.375, for 2 up to 1.1875, for 4 to 1.1094, for 8 to 1.0586. For 1 and 2
  that's a digit of −1 chosen when twice the remainder is below −0.75, in units of the
  mantissa; for 4, 8 and 16 the same test at −0.875, −0.9375 and −0.96875.

- **The EE's FPU has the same divider.** DIV.S gives what the VU's DIV gives in 20,000 pairs,
  and SQRT.S and RSQRT.S what SQRT and RSQRT give in 4,000 each, without a difference
  (`tests/hardware/fpu_div_probe.c`). The FPU answers 64,000 divisions in a few seconds, so the
  rest of this was measured through it. The emulator's own DIV.S differs from the console's in
  7,688 of the same 20,000, where its VU DIV differs in about half.
- **The final remainder runs from −0.92 to +0.91 of the divisor,** over 640,000 quotients
  (`efu-divider-extremes.py`): digits of −1, 0 and 1, two bits' worth to a step at most, since a
  radix-4 division with digits to ±2 keeps within two thirds.
- **Its choice isn't a function of the remainder and the divisor.** No thresholds fit one
  divisor, in radix 2 (`efu-divider-thresholds.py`: 16 to 85 misses in 500) or radix 4 with six
  (`efu-divider-radix4.py`: 47 to 113 in 1,500). Something the remainder's value doesn't hold
  decides the close ones, as the split of a remainder kept in carry-save form would.
- **Dividing by 1.5 shows it.** A quotient there ends a third or two thirds of a last place past
  its floor, and the divider gives the nearer in all but 1,172 of 320,000, each a third rounded
  up. Every one of those has no two zeros together in the quotient's last 15 bits or more, and
  none of 53,000 with a shorter such run is one (`efu-divider-by-1.5-runs.py`): the divider is
  carrying something along for about 14 steps. A radix-2 division in carry-save form, its digit
  from the top bits of the sum and carry words each cut to 2 fraction bits, +1 from an estimate
  of 0.75 and −1 below −1, makes exceptions from exactly 15 bits on as well
  (`efu-divider-carry-save.py`), and every one a PS2 makes, but 2.6 times too many: a PS2 makes
  fewer the more zeros the run has.

**What 2026-12-02 added** (`experiments/2026-12-02/divider`):

- **The first subtraction is exact.** With the two words started as N − D and nothing, a model's
  results for N = D ± k turn at sharp values of the divisor, as a console's do; started as N
  alone they turn raggedly, by the divisor's low bits. With it some offsets come out whole
  (k = −8, all 4,000 divisors), others turn at the wrong place (k = 1 at 1.4375 for a
  console's 1.375).
- **A table on the two words' top bits is nearer than any thresholds on their sum.** With every
  step passing the words through the adder, a digit of 0 too, a table indexed by six bits of
  each word and changed an entry at a time toward 200,000 of a console's quotients gives 97%
  to 99% of quotients it wasn't fitted to (random pairs, reciprocals, N = D ± k), where the
  best pair of thresholds gives 93%. It differs from "+1 from 3/4, −1 below −3/4" in 130 of
  its 4,096 entries, all near those two lines.
- **No table of that kind was shown to be exact, or shown not to be.** A search with
  backtracking (`solve.cpp`) ran out of time on offsets of 1 and 2 alone. Traced by hand, the
  same clean remainder between −1 and −3/4 takes −1 after a digit of +1 and 0 after −1, which
  would mean the digit goes by more than the two words; the search didn't confirm that.

- **The digit goes by the digit before as well.** *Fitted, later the same day.* The hand trace
  was right: with the last digit in the table's index beside the two words' top bits
  (`table-prev.cpp`), the fit gives 99.8% of 144,000 quotients it wasn't fitted to, where the
  table on the words alone gives 97.4%. Two digits back, a fourth bit of each word, or the
  divisor's top bits in the index as well, add nothing: 99.8% to 99.9% each. After a digit
  of 0 the table differs most from the one after +1 or −1, which are alike. The words do go
  through the adder on a digit of 0: left alone then, no table passes 96%.
- **A root is the root cut to 24 bits or one more,** as a quotient is: of 128,000 roots asked
  of a console's FPU, at both parities of exponent, 24% are one more, and never when less
  than half a last place is left over. One threshold on what's short of the next root, 43/128
  of 2^24, tells 94.4% of them and no other tells more (`sqrt-rule.py`).
- **The square root picks its digits the same way.** With the root so far standing where the
  divisor does, w′ = 2w − q(S + q·2^-(j+2)) for w = 2^j(X − S²)/2, and the digit taken from
  the division's table as it stands, fitted to quotients alone, 127,424 of 128,000 of a
  console's roots come out, 99.6% (`sqrt-table.cpp`). So it's one unit with one way of
  choosing, and what's learnt of either serves both. Learning on roots and quotients
  together changes four entries and gains three roots in 64,000 kept back: the table has
  what its form can hold, and the rest is something its index lacks.
- **Two readings of why the last digit counts didn't hold.** A divider that takes several
  digits from one look at its words, carrying its estimate between looks with a short adder
  (`groups.cpp`), and one that picks each digit from the three words going into the adder
  and not from what comes out (`ahead.cpp`), each get 94%, no more than plain thresholds.

**What the emulator does:** `ps2_float::divide` and `square_root` step this way with the
fitted table, 223 entries off the plain rule over the three digits before: a fit and not a
rule. They keep to what's measured without exception, that an exact quotient is given
exactly and a result is the cut one or one more. DIV, DIV.S, SQRT, RSQRT and the EFU's
reciprocals and roots all go through it. Of each kept suite's 480 results a console's are all
of `values-div`, 479 of `values-rsqrt` and `values-ercpr`, 477 of `values-sqrt`, and 476 to
479 of the EFU's roots, where the table without the digit before left 9 quotients off and one
threshold on the root's remainder left 24 to 35 roots off.

So the divider is a radix-2 SRT kept in carry-save form, shared by quotients and roots, whose
digit goes by the top of its two words and by its last digit. The table is right for 998 in
1,000; the logic it stands for isn't found. SQRT's errors run from −0.92 to +0.46 of a last
place, as a quotient's from 1 up do.

## XGKICK's pace

*Measured* by vu-probe's `xgkick-pace`, with the GIF reset and idle. VU1 kicks a
PACKED packet of 31 A+D writes to the GS's LABEL, the kth setting bit k of LBLID alone, and then,
m cycles after the XGKICK's pair, writes over the kth at m + k, one SQ a pair, with one that
clears its bit. SIGLBLID afterwards says which PATH1 read first. For every m from 0 to 80, the
kth was read in time from m = 3 + 2k on: counting from the XGKICK's cycle x, PATH1 reads the kth
quadword after the tag at x + 3 + 3k, one quadword every three of VU1's cycles, and a write in
the same cycle comes first. Its packet's data is read as PATH1 goes, not when the XGKICK runs, so
a program may reuse what's been sent already, and only that. What it has read still goes to the GIF as before, 8 quadwords a burst.

A packet without EOP goes on round data memory until one ends: the BIOS's first kick, at 0x12, is
a tag of NLOOP 2 with EOP clear followed by zeroes, and ends only in what its next program writes,
hundreds of thousands of cycles later. Read at its pace, PATH1 must keep reading by time while
VU1 is stopped, or the menu draws nothing. Not measured on the console.

## In the emulator

What the emulator does with what's above, kept apart from it: none of this is the console's.
How closely it matches each suite is in [accuracy-status.md](../accuracy-status.md).

### What the emulator does with this

- Q and P latencies, the flags' four-cycle delay and WAITQ are modelled as measured; WAITP, and a
  new EFU instruction waiting for the last, let go a cycle before the latency.
- Data hazards are modelled by these rules, in `src/vu/vu_hazards.cpp`: each field of each VF,
  and each VI, has the cycle it's ready, and a pair waits for whatever it reads, interpreted or
  compiled. Every timed case above matches the console to within its measurement. The JIT checks
  a read only where a stall can happen, in a block's first three pairs or within three of a write
  in it, since dynamic stalls only lengthen distances.
- VU1's stalls are guest time: a burst lasts as many EE cycles as the unit's own count, stalls
  included, rather than one a pair.
- ILW and ILWR take their fields as measured (`vu_integer_load_fields()`), in both engines, and
  so does the EE's macro VILWR, though only microprograms were measured.
- MFP's, RGET's and RNEXT's results are ready four cycles on, and a VI an ILW loads waits for
  the load even when an integer instruction writes it meanwhile, as measured.
- The EFU's sums, ESIN, EEXP and EATAN are computed as above, in PS2 arithmetic; its divisions
  and roots by the divider's fit.
- A COP2 transfer with the I bit, and every macro instruction, runs VU0's microprogram to its
  end first, in both engines. VCALLMS, reads of VPU_STAT and writes of CMSAR1 and FBRST bring the
  devices up to the EE's time first, and a program reads as running until its last pair's cycle.
- **Floats.** The reference computes the VUs' arithmetic exactly, bit for bit as above
  (`--exact-floats` in the playable emulator). The playable emulator uses the host's SIMD:
  operands with exponent 255 clamp to the host's largest value, exponent 0 reads as zero, and
  rounding toward zero, set in the host's float mode, gives the largest value on overflow as the
  PS2 clamps. Over 2,000 random instructions of every kind it's within the last place of the
  exact path, with the same zero and sign flags; underflow is flagged where non-zero operands
  give zero, but not for an exact cancellation. The probes run with exact floats.
- **Bursts and VIF1.** The reference's interpreter stops a burst where VIF1's next write is due,
  so a program's loads see memory as it was then. The playable emulator's JIT runs a block
  whole, past that point, and may differ in time.

**VU0.** The EFU's instructions take no time on VU0, and WAITP and MFP don't wait there; P gets the
result VU1 would give, at once, as what a PS2's P holds then isn't measured. Every difference left
in `vu0-hazards` and `vu0-hazards-more` is about 46 cycles in a whole program, which is the
console's polling and not VU0 ("VU0").

## Open

- **The logic behind the divider's table** ("The divider"): DIV, SQRT and RSQRT, the EFU's
  roots and reciprocals and the EE FPU's DIV.S, SQRT.S and RSQRT.S go by a table fitted to a
  console's quotients, on the two words' top bits and the digit before, right for 998
  quotients in 1,000 and 996 roots. Why the digit before counts, and the last two in 1,000.
- **EEXP's last step** ("The EFU's results"): 3 of `values-eexp`'s 480 are still a step off.
- **XGKICK with the GIF busy,** on PATH3 or with a second XGKICK waiting; and whether PATH1's
  pace is the GS's or the GIF's, with packets the GS takes more slowly.
- **What VU0 does with the EFU's instructions** beyond taking no time, and why the EE's poll
  of VPU_STAT sees a program's end some 50 cycles late at four phases in ten.
