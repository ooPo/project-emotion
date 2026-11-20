# VU1, measured on hardware

What a real PlayStation 2's VU1 does in time, measured by running small microprograms on a
console: when results of the division unit and the EFU become visible, when the flag tests see
new flags, how long waits and data hazards stall, and what the random number generator gives.
It's written for anyone writing microcode or an emulator who needs more than the VU User's Manual
says, or than other emulators' tables assume.

Everything here was measured on one console, a networked PS2 running ps2link. The data is in
`tests/hardware/results`, as `vu-*.cmd.gz` and `vu-*.out.gz`, and `scripts/vu-probe` repeats every
measurement; `--offline` compares the emulator with the saved answers.

## How it's measured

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
emulators use, which until now had nothing behind them in this project but those tables.

**Flags.** The MAC flags, the status flags and the clipping flags written by an instruction are
seen by FMAND, FSAND and FCGET from a gap of 3 on: four cycles after it. With a gap of 0, 1 or 2,
the tests see the flags from before.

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

## Random numbers

RINIT, then RNEXT after RNEXT, from four seeds, give the same 23-bit sequences on the console as
the emulator's generator: R shifts left by one, taking in bit 4 exclusive-or bit 22. Those taps
had come from memory of another emulator; they're confirmed.

## What the emulator does with this

- Q and P latencies, the flags' four-cycle delay and WAITQ were already modelled this way, and
  match.
- WAITP, and a new EFU instruction waiting for the last, now let go a cycle before the latency.
- Data hazards are modelled by these rules, in `src/vu/vu_hazards.cpp`: each field of each VF,
  and each VI, has the cycle it's ready, and a pair waits for whatever it reads, interpreted or
  compiled. Every timed case above matches the console to within its measurement.
- VU1's stalls are guest time: a burst lasts as many EE cycles as the unit's own count, stalls
  included, rather than one a pair.
- MFP's, RGET's and RNEXT's results are ready four cycles on, and a VI an ILW loads waits for
  the load even when an integer instruction writes it meanwhile, as measured.
- The EFU's results were a bit or two off in the last place, computed with the host's floats;
  measured over many inputs, they're now as below.

### The EFU's results

Measured with `vu-probe`'s `values-` suites (2026-11-15): each EFU instruction over 480 inputs
across its range, every result stored. The EFU had been modelled with the host's IEEE
arithmetic.

- **Sums are PS2 arithmetic, rounding toward zero.** ESADD, as x·x + y·y + z·z added in that
  order, and ESUM, x + y + z + w, match in all 480 results each, where the host's were 1 to 3
  in the last place out in most.
- **ESIN is the manual's series,** x + S1·x³ + S2·x⁵ + S3·x⁷ + S4·x⁹ with the manual's
  coefficients, each power by repeated multiplication and the terms added from the lowest, in
  PS2 arithmetic: 479 of 480. Nested products (Horner's form) or the host's arithmetic get
  fewer than half.
- **EEXP is near the manual's series,** 1 / (1 + E1·x + … + E6·x⁶)⁴: within 17 in the last
  place for x from 0 to 8, worst for small x, where the host's exp(−x) was thousands out past
  x = 4. Not exact yet.
- **Divisions and roots aren't truncated.** ERCPR, ERSQRT, ERSADD and ERLENG are nearer the host's
  correctly rounded results (ERCPR 416 of 480) than truncated ones (250), but neither: a PS2
  rounds up remainders from 0.15 of the last place and keeps some up to 0.75, as an iterative
  method's error would. ESQRT and ELENG are nearer truncated (379 and 365 of 480).
- **EATAN isn't the manual's series over its whole range.** That series, in t = (x − 1)/(x + 1),
  is only near for x near 1, where a PS2's EATAN is within a few in the last place everywhere,
  so it must reduce the argument some other way; the host's atan is nearer (and atan2 for the
  EATANxy and EATANxz).
