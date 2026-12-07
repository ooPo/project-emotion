# The EE

What a PlayStation 2's EE core does that its manuals leave out or get wrong: its identity and
reset state, its instructions, its FPU, its memory map's odd corners, its interrupts and Count,
the registers no manual names, and how long its work takes. It's written for anyone emulating
the R5900, or programming it directly, and it's the one place this project keeps what it knows
about the core: [discoveries.md](../discoveries.md) only tells the story of the surprises, and links
here. The EE's DMAC, VIFs and GIF are in [vif-hardware.md](vif-hardware.md), its vector units in
[vu-hardware.md](vu-hardware.md), and the IPU in [ipu-hardware.md](ipu-hardware.md);
[rethinking-time.md](../history/rethinking-time.md) says why the core's timing matters to everything else.

Each fact says how it's known:

- **Measured:** on a console, by a probe in `tests/hardware`.
- **Manual:** stated in Sony's EE Core User's Manual or Instruction Set Manual.
- **ps2tek:** stated in [ps2tek](https://psi-rockin.github.io/ps2tek/).
- **Observed:** in the BIOS's code, or in what the BIOS and games do on the emulator.
- **Recalled:** from memory of other emulators, the weakest, and unconfirmed.

## How it's measured

Two probes run on the console through ps2link, from `tests/hardware`. Everything measured here
was measured on one console, a SCPH-30001 ([which one, exactly](README.md#the-console)), not the SCPH-39001 whose BIOS the emulator boots:

- **`scripts/ee-timing`** (`ee_timing.c`) times loops of instructions with Count. Its answers are
  in `tests/hardware/results/ee-timing.out.gz`, `--offline` compares the reference with them, and
  `--jit` the playable emulator's JIT.
- **`scripts/ee-probe`** (`ee_probe.c`) reads what the manuals leave open: PRId and FCR0, which of
  Cause's bits INT0 raises and how late INT0 and INT1 arrive, the registers no manual names, and
  how the scratchpad's channels hold the bus. It prints what it finds, compared by hand.

## Identity and reset

- **PRId and FCR0 both read `0x2E20`.** *Measured.* Other consoles read other revisions:
  ps2autotests' kept answers are from one whose FCR0 reads `0x2E30`.
- **CFC1 reads FCR0 by any register number from 0 to 15 and FCR31 by any from 16 to 31.**
  *Measured* (`scripts/fpu-probe --set control`). CTC1 writes FCR31 by number 31 alone: a
  write by any other number changes nothing. FCR31 keeps `0x0083C078` of what is written and
  always reads bits 0 and 24 set.
- **One ROM boots both CPUs,** which read PRId first to find out which they are (*observed*; see
  [iop-hardware.md](iop-hardware.md#the-core)).
- **The reset state runs a program from `kuseg` with an empty TLB.** *Manual.* `kuseg` is
  unmapped while `Status.ERL` is set, which it is at reset, so a program can run from
  `0x00100000`. Clearing ERL without a mapping makes the same code fault, so a test program that
  needs handlers moves to `kseg1` first.
- **The Reset exception's section is the better guide to reset values.** *Manual.* `Status.BEM`
  is "undefined" in the register table, but 0 there.
- **D_ENABLER doubles as the chip's identity.** *Observed, ps2tek.* The BIOS's `InitRDRAM` reads
  `D_ENABLER` at `0x1000F520` and looks it up in a table at `0x9FC43C80` of values such as
  `0x1201` and `0x2000`; not found, it fails with -14 and the boot parks in a loop that jumps to
  itself, at `0xBFC00928`. ps2tek says a SCPH-39001 expects `0x1201`. After the BIOS, the
  console's reads `0x210C` (*measured*), what the BIOS left there.

## Instructions

All *manual*, and none of it the way a MIPS programmer would expect:

- **An untaken branch still has a delay slot,** and a branch can target the next instruction, so
  comparing the next PC with PC + 4 can't tell a delay slot. An exception in one must set
  `Cause.BD` and restart at the branch, so an emulator needs an explicit flag.
- **`MULT rd, rs, rt` writes rd too,** and so do MULTU and the pipeline-1 forms. `MULT1`, `DIV1`
  and the like use the upper halves of HI and LO.
- **`LQ` and `SQ` can't be misaligned:** they clear the address's low four bits rather than
  raise an address error.
- **`PABSH` and `PABSW` saturate,** though the manual says "truncated": its values show `0x8000`
  becoming `0x7FFF`.
- **`PDIVBW` divides four words by one signed halfword,** and each remainder is kept whole.
  *Observed* in ps2autotests' recorded output (`cpu/ee_simd/muldiv`): by zero, HI holds the
  dividend's 32 bits, not 16 of them sign-extended, which is what the manual's wording
  suggests and this page used to say.
- **Branches in each other's delay slots go by where they sit, not by what they are.**
  *Measured* (`scripts/fpu-probe --set branch`: two, three and four of BEQ, BEQL, BC1T, BC1TL
  and J in a row, each the delay slot of the one before, all taken, 120 cases marking which
  instructions ran, 2026-12-02). Not valid MIPS, and definite on a PS2. The EE issues
  instructions in pairs from 8-byte boundaries, and three rules give 110 of the 120:
  - **Two branches in one pair, the first not itself a slot:** the first is dropped, and the
    second goes as if alone, the word after it its delay slot.
  - **A branch that starts a pair and is a taken branch's slot, with something other than a
    branch after it:** its target is taken at once, in place of the first's, and nothing runs
    between.
  - **The same with a branch after it in its pair:** both are dropped, and the first branch's
    target is taken.

  So two in a row never run the first's target, which the textbook pipeline has running as
  the second's delay slot; and four in a row end at the second target from a boundary and at
  the first from a word past one. ps2autotests' `cpu/ee/branchdelay` and
  `cpu/ee_fpu/branchdelay`, recorded on another console, come out the same.
- **Two corners of that the rules don't give.** *Measured*, the same probe. A likely branch a
  word past a boundary, followed by two plain ones, runs none of the marked instructions at
  all, and followed by three, runs the fourth's target (8 cases; likely ones after it, or a
  plain one first, follow the rules). And four BC1T from a boundary straight after the compare
  that sets the condition end at the fourth target, where with the compare long before they
  end at the second, and where BC1TL ends at the second either way (2 cases; ps2autotests'
  console does the same). J with a branch in its delay slot hung the console and isn't in
  the probe.
- **And such runs go by more than their place in a pair.** *Measured, and not kept as a
  suite* (`experiments/2026-12-02/branch-runs`, 576 runs of two to four BC1T, BC1TL or BEQ
  with one of eight instructions 0 to 3 words before the first). Three things show:
  - **Four BC1T from a boundary end at the fourth target after any FPU instruction, not
    only a compare:** ADD.S, MTC1, CTC1 and DIV.S up to three words before do it as C.EQ.S
    does, in most places, and NOP, ADDIU and MULT don't. BC1TL kept to the rules in every
    case, 192 of 192.
  - **Where the code sits matters.** The same program built again, with the cases a few
    words along, answered 52 of the 576 differently; each build answered the same every
    time it ran.
  - **A target can be left one instruction in.** Some runs execute the first instruction at
    a target and then go somewhere else, in nine cases to a few words past the end of the
    whole case. A second probe, which put each run at a chosen word of a 64-byte cache line
    and ran it four times, had one run of four leave that way on its second time and by the
    rules on the other three, and then hung the console on two BC1T at word 3.

  So the rules above are what a run does in most places, and the rest depends on state
  this page can't name: the cache line, or what the branch predictor last saw there.
  Nothing here is modelled beyond the three rules, and the probes aren't run again without
  a reason: they can leave a PS2 needing its reset button.
- **A branch on the FPU's condition sees a compare's result at once.** *Measured* (the same
  probe, 128 cases): BC1T, BC1F and their likely forms 0 to 3 instructions after a compare
  that changes the condition or doesn't, on a boundary or off it, all take the new one.
- **SA is a count of bytes, 0 to 15.** *Observed* (`cpu/ee_simd/funnel`). MFSA reads back
  what MTSA wrote cut to four bits, MTSAB's count of bytes, and twice MTSAH's count of
  halfwords; QFSRV shifts by eight times it.
- **`PHMADH` and `PHMSBH` leave a by-product in HI and LO.** *Observed*
  (`cpu/ee_simd/muldiv`). Each sum goes to an even word of LO or HI as the manual says, and
  the word above it takes the product of the pair's upper halfwords, inverted for PHMSBH.
- **Small slips:** `LW`'s restriction says "halfword alignment" for word alignment, and `C.LE.S`'s
  description repeats the wording for "less than".

### Cause at an exception

*Measured,* 2026-12-03, with `tests/hardware/cause_probe.c`: a handler of the program's own,
given to the kernel for each kind of exception, keeps Cause as it finds it.

- **Cause reads `0x7000xxxx` from reset:** BD2, bit 30, and CE, bits 28 and 29, all set. A
  program's first look, before any exception of its own, finds `0x70008020`, the kernel's last
  syscall.
- **CE changes only when a coprocessor is unusable, and stays.** With FPU's bit of Status clear,
  `add.s` leaves `0x5000802C`; with COP2's clear, `cfc2` leaves `0x6000802C`. A BREAK, a trap or
  a TLB miss afterwards still reads 1 or 2 there, where the manual gives CE no meaning.
- **COP3's opcode is a reserved instruction,** code 10, not a coprocessor unusable, and leaves
  CE alone.
- **BD is set in a taken branch's delay slot** (`0xF0008024` for a BREAK there) and cleared by
  the next exception outside one.
- **BD2 and EXC2 are the second level's,** and none of these changes them: see the breakpoint
  registers below. The probe leaves them out of what it prints, with CE until it has made a
  coprocessor unusable itself, since a program finds in them what the console did before it.
- **The codes** are the manual's: 2 and 3 for a TLB miss on a load and a store, 4 and 5 for
  address errors, 9 BREAK, 10 reserved instruction, 11 coprocessor unusable, 12 overflow, 13
  trap. Status inside the handler is the program's with EXL set (`0x70030C13`).

The console gives the same answers started by ps2link and by ps2mcp; ps2link's are the ones
kept, as `ee-cause.out.gz`.

### The breakpoint registers

*Measured,* 2026-12-03, with `tests/hardware/breakpoint_probe.c`: 55 tests, each a few
instructions run with one breakpoint set and a handler of the program's own at the vector.
BPC is the control register; IAB and IABM are an instruction's address and its mask, DAB and
DABM a load's or a store's, DVB and DVBM the value's. A mask's set bits are the ones compared.

- **The exception is of the second level.** It goes to `0x80000100` with ERL set and EXL as it
  was (Status `0x70030C15` from user mode), the return address in ErrorEPC and EPC untouched.
  Cause's code stays what the last first-level exception left; EXC2, bits 16 to 18, becomes 3,
  and BD2, bit 30, is set if the instruction was in a delay slot and cleared if not. ErrorEPC
  is then the branch's address.
- **An instruction breakpoint** needs IAE, bit 31, and the bit of the mode the EE is in: IUE
  26 for user, ISE 25, IKE 24 for kernel, IXE 23 with EXL set. It stops the instruction before
  it runs, and sets BPC's bit 0. IAB's low two bits don't count.
- **A data breakpoint** needs DRE, bit 30, for loads or DWE, bit 29, for stores, and its mode's
  bit: DUE 21, DSE 20, DKE 19, DXE 18. It stops the access before it's made, with memory and
  the register as they were, and sets BPC's bit 1 for a load or bit 2 for a store.
- **The address compared is the instruction's own,** the base plus the offset, all 32 bits and
  nothing of the access's width: a byte load of address + 1 passes a breakpoint on the word's
  address and is stopped by one on address + 1; LWL of address + 3 likewise; a doubleword,
  a quadword or a halfword that covers the watched address without starting there passes.
- **With DVE, bit 28, the value must match too.** A store is still stopped before it's made.
  A load can't be: it's made, and the exception comes before the third instruction after it,
  with two run in between; after a load in a taken branch's delay slot it comes at once, before
  the instruction at the branch's target. The value is the register's low word, for a byte and
  a doubleword load alike.
- **BED, bit 15, turns every breakpoint off,** and then nothing is marked hit in BPC. Without
  its mode's bit a breakpoint does nothing and marks nothing either.
- **ITE and DTE, bits 17 and 16, change nothing seen here:** the exception is raised with them
  clear.
- **An instruction's breakpoint comes before a data one** on the same instruction, and only
  its bit is set.
- **The hit bits stay** until BPC is written.

***In the emulator,*** the interpreter checks them, before each instruction and before each
load or store, only while BPC has a breakpoint on and BED clear; the JIT runs nothing of its
own then and steps the interpreter. With ERL set none is raised.

Not asked: a breakpoint while ERL is set, the supervisor's mode, an unaligned quadword's
address, a coprocessor's load or store with a value, and the vector with BEV set. A breakpoint
left on re-raises at the same instruction for ever, so the handler turns them off.

## Floating point

The FPU isn't IEEE 754:

- **An exponent of 255 is an ordinary number.** *Manual.* There's no NaN or infinity, and the
  largest value is `0x7FFFFFFF`; an "infinity" bit pattern multiplies like any other.
- **In `MADD` too, whatever the manual says.** *Measured* (`scripts/fpu-probe --set
  arithmetic`, 2026-12-02: MADD.S, MSUB.S, MADDA.S and MSUBA.S over 25 edge values in each of
  the accumulator and the two operands, and 7,000 random cases, with the flags each leaves).
  The manual's pseudo-code treats an exponent of 255 as an overflow, in the accumulator on
  entry too, and leaves the accumulator alone when the product is zero. A PS2 does neither.
  The result is the accumulator plus or minus the product by the ordinary ADD.S, with ADD.S's
  flags, so −0 and a zero product make +0, and an accumulator of `0x7F800000` is a number.
  The multiply adds two things: a product that overflows is the result whatever the
  accumulator holds, the largest value with the product's sign, or the other sign in MSUB.S,
  with O and SO; and one that underflows adds as zero and sets SU alone. Every case whose
  product the emulator has right comes out so, 36,843 of the 38,250; the rest are MUL.S's
  last bit, below.
- **`DIV.S` clamps without setting O or U.** *Manual.* Its operation lists only the I and D flags.
- **`RSQRT.S` by zero takes the numerator's sign alone, and `SQRT.S` of −0 is +0.** *Measured*
  (`experiments/models/efu_ask.py`'s `ask_fpu`, 2026-12-02, after ps2autotests'
  `cpu/ee_fpu/sqrt` showed it): the largest number, positive for +0 or a positive numerator
  over either zero and negative for −0 or a negative one, where DIV.S by zero takes both
  signs. The root of a negative number is its size's.
- **Addition keeps one guard bit.** *Measured* (`scripts/fpu-probe`: ADD.S and SUB.S over 540
  pairs whose exponents differ by 0 to 26, signs mixed). The manual says guard, round and sticky
  bits aren't used. Aligning the smaller operand with one bit kept below the result, then
  truncating, gives all 1,080 results; with none, 822; with two, 960; exactly, then truncated,
  832. The emulator, which had kept one from memory of PCSX2, matches all of them, and all of
  9,000 more at every alignment, at both ends of the range, and cancelling
  (`--set arithmetic`).
- **A sum that underflows keeps its fraction.** *Measured* (the same set, and 500 of its
  cases through VU1's ADD, which does the same). Where a difference normalises to an exponent
  below 1, the result has an exponent of 0, the sign, and the normalised fraction:
  `0x00800000` − `0x00FFFFFE` is `0x807FFFFC`, with U and SU. It's zero to anything that
  reads it as a number, and the VU sets Z for it, but MFC1 and a store see the bits. A
  product that underflows is a plain signed zero. One rule gives every underflow asked, 692
  in a first 20,000 sums.
- **`MUL.S` isn't the exact product cut short.** *Measured* (the same set, and
  `experiments/models/fpu-mul-booth.py`, 86,000 products). It's the same value or one step
  lower: one in a thousand of random pairs, but 1,973 of 2,000 where the first operand is
  1.0 and the second anything, and none with them the other way round. So 1.0 × x is mostly
  not x, and x × 1.0 always is. VU1's MUL does the same, so it's one multiplier. It behaves
  as a Booth multiplier, radix 4 over the second operand, that drops every row's columns
  below the twelfth and with them the 1 that completes a negative row; that model gives
  2,986 of 3,000 with 1.0 first and 38,538 of 40,000 products chosen to sit just above a
  step, so it's close and not complete. **The emulator multiplies by that model** since
  2026-12-02, as a fit: the exact product less what the rows lose
  (`ps2_float::multiplier_loss`), which gives 59,093 of `fpu-arithmetic`'s 59,250 results
  where the exact product gave 55,575, and all of ps2autotests' `cpu/ee_fpu/muldiv`.
- **With 1.0 first, which digits are negative decides it, without exception.** *Measured*
  (`experiments/2026-12-02/multiplier/one-first.py`, 3,000 products). 1.0 × x is exactly x
  when none of x's Booth digits 0 to 5 and 7 is negative, digit 6 being free, and also when
  digit 5 and digit 7 are both negative and none below 5 is: 13 of 13, and 1 of 1 with digit 6
  negative too. Every other x is a step low. The model has the first rule and not the second,
  which is all 11 of its misses with 1.0 first in the kept suite: two losses at columns 12 and
  14 that a console doesn't lose when they come together. No variant of the model that
  restores them (`variants.py`) or cuts the groups' joins differently (`tree.py`) does better
  on products of every row.
- **The multiplier adds its rows in groups, and a carry between groups can be lost.**
  *Measured* (`experiments/models/fpu-mul-rows.py`, 107,000 products whose second operand
  has one, two or three Booth digits below its top, so only those rows are at work, each
  chosen to end just above a step). Rows 1 to 3 lose between them only what's below column
  12, and so do rows 4 to 6. Row 0 with any of rows 1 to 3 loses column 12 too, and rows 0
  to 3 with any of 4 to 6 lose columns 12 and 13: where two groups meet, the low columns
  of one don't carry into the other. Row 0, plus rows 1 to 3 cut at column 13, plus rows 4
  to 6 cut at column 14, plus the rest, gives all 29,920 products of two rows, where every
  row cut at column 12 gives 28,452. Three rows from different groups break it in 175 of
  62,208, the console losing less each time: digit 7's 1 at column 14 is dropped when its
  row is alone, and kept when a carry out of columns 12 and 13 is lost beside it, the two
  coming through as one at column 15. With every row at work the grouped sum is no better
  than the plain one, 38,466 of the 40,000 against 38,538, so the tree that joins the
  groups isn't found.

## Memory

- **The scratchpad's TLB entry breaks the page rules.** *Manual.* An entry with the S bit has a
  `MASK` of zero, which would mean a pair of 4 KB pages, yet it maps all 16 KB, so its match has
  to ignore the usual mask.
- **A TLB entry's cache field holds three values, and a scratchpad entry's holds one.**
  *Measured* (Project Tabula's `probes/tlbwrite.c`, SCPH-30001, 2026-12-07, 48 results). An
  entry written with each field from 0 to 7 reads back 3 (cached) and 7 (uncached-accelerated)
  as written and every other value as 2 (uncached). An entry with the S bit reads back 3 in
  both halves whatever was written. The manual says a scratchpad entry reads back as uncached.
- **The BIOS's first stack is in the scratchpad.** *Observed.* The kernel maps it with TLB entry
  0 and runs on `0x70003FF0` before main memory is set up.
- **The EE's accesses to a DMAC register wait for a scratchpad transfer to finish.** *Measured.*
  See [vif-hardware.md](vif-hardware.md).

## Interrupts

- **INT0, the INTC's, is Cause's IP2 (bit 10); INT1, the DMAC's, is IP3 (bit 11).** *Measured.*
  The EE Core User's Manual's Cause table has them the other way round; ps2tek's Status table
  has them right. With interrupts off and an INTC request pending, IP2 rises. A VBLANK handler
  can't show it, as the kernel clears the request before calling one.
- **An interrupt reaches the core late, and a poll sees what raised it.** *Measured.* Unmasking a
  pending INTC request with a write to I_MASK, then storing Count until the exception, gives 12
  to 74 cycles from the write to the exception, and 212 or more to the kernel's handler. For the
  DMAC, unmasking a finished transfer's status in D_STAT, 3 to 5 cycles, then 795 or more. So a
  loop that clears a request, enables interrupts and polls I_STAT or D_STAT for it sees it in 64
  of 64 rounds on the console, though the handler, which clears it, runs each time. Clearing or
  masking a request takes effect at once. Games depend on it: Jak and Daxter: The Lost Frontier
  waits for VBLANK start this way.

## Count, and the clock

- **Count advances every cycle, whatever the core is doing.** Games time themselves by it: Bink
  films read Count and divide by 294,912, the EE's cycles in a millisecond. *In the emulator,*
  Count and Random are brought level with guest time before each run, however much the EE idled
  or skipped, and an idle EE wakes when Count reaches Compare.
- **The timer interrupt comes before the instruction on whose cycle Count reaches Compare.** Both
  the interpreter and the JIT take it there.
- **The BIOS measures the CPU's clock against H-blanks.** *Observed, ps2tek.* The boot spins
  reading `T0_COUNT` tens of thousands of times, then reports `cpuclk:295Mhz detected`. ps2tek
  says a SCPH-39001 counts H-blanks with an EE timer, where a SCPH-10000 uses Count. So the
  timers' clocks, guest time and the video's line rate have to agree.

## The performance counters

*Measured* (`scripts/fpu-probe --set counters`, 2026-12-02, 221 results, each count three
times over and the same every time).

- **PCCR keeps `0x800FFBFE`:** CTE, and for each counter four mode bits and five of event.
  Bits 0 and 10, and 20 to 30, read 0.
- **The registers go by the instruction's low bits.** With the lowest set it's a counter, the
  next bit saying which, so MFPC and MTPC by any even number reach PCR0 and by any odd one
  PCR1. With it clear it's PCCR: MFPS reads it by any number, and MTPS writes it by an even
  one and does nothing by an odd one.
- **A counter counts only in the modes its bits name,** and a program loaded through ps2link
  runs in user mode: of EXL, kernel, supervisor and user, only the last counted. With CTE
  clear, or no mode bit, nothing counts.
- **What the events count,** over 256 rounds of three NOPs, a count and a branch back, 1,541
  instructions with what's around them:

  | Event | Counter 0 | Counter 1 |
  |---|---|---|
  | 0 | 0 | 256: a branch a round |
  | 1, the processor's cycles | 780 | 779 |
  | 2 | 2: instructions issued singly | 771: issued two at once |
  | 3 | 256: branches | 1: a branch mispredicted |
  | 4 | 1 | 0 |
  | 12 | 1,541: instructions | 1,541 |
  | 13 | 1,285: those not in a delay slot | 1,285 |
  | the rest | 0 | 0 |

  So six instructions a round take three cycles, two at a time, and the loop's branch is
  mispredicted once. The names beside the counts are the manual's events, which the counts
  fit.
- ***In the emulator,*** the registers and their bits are as above. The reference counts
  the events that go by instructions as it runs each one: 12, 13, branches (event 3 on
  counter 0 and event 0 on counter 1), and event 2 from its own pairing of instructions,
  which gives the console's 2 issued singly and 769 pairs for the console's 771. Event 1
  counts the emulator's own cycles, 776 for that loop against the console's 780. Both gaps
  would be four more instructions issuing after the write that stops the counting, which
  isn't modelled. The mispredicted branch (event 3 on counter 1) and event 4 read 0, and the
  exception a counter raises on reaching its top bit isn't raised. The playable emulator's
  compiled blocks count cycles alone.

## Registers no manual names

The BIOS writes and reads registers ps2tek doesn't document:

- **`KPUTCHAR`, `0x1000F180`,** takes the kernel's console text a byte at a time, each after a
  read of `0x1000F130` (*observed*). It's the first thing worth wiring up: it turned a silent boot
  failure into `failed to initialize memory: InitRDRAM returned -14`.
- **`0x1A000000` to `0x1A000010`.** *Observed, recalled.* The kernel writes `0x1A000006`,
  `0x1A000002`, `0x1A000010` and `0x1A000000`, then loops until `0x1A000006` reads nonzero. The
  emulator cycles it through 0, 1 and 2, as PCSX2 is remembered to; what the block is isn't known.
- **The rest, as the console reads them after the BIOS and ps2link.** *Measured.* What they do is unknown.

  | Address | Value |
  |---|---|
  | `0x1000F100` | `0x00000020` |
  | `0x1000F110`, `0x1000F120`, `0x1000F140` | `0` |
  | `0x1000F130` | `0x00000002` |
  | `0x1000F150` | `0x0000001E` |
  | `0x1000F400` | `0x00000004` |
  | `0x1000F410` | `0x0207F090` |
  | `0x1000F420` | `0x00001454` |
  | `0x1000F430` | `0x00400000` |
  | `0x1000F440`, `0x1000F450`, `0x1000F470` | `0` |
  | `0x1000F460` | `0x00000007` |
  | `0x1000F480` | `0x00001280` |
  | `0x1000F490` | `0x00882222` |
  | `0x1000F500` | `0x00000001` |
  | `0x1000F590` | `0x00000070` |

## How long its work takes

*Measured* with `scripts/ee-timing` (`tests/hardware/ee_timing.c`) on the SCPH-30001.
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
## In the emulator

What the emulator does with what's above, kept apart from it: none of this is the console's.
How closely it matches each suite is in [accuracy-status.md](../accuracy-status.md).

**Interrupts.** INT0 reaches the core 12 cycles after the INTC raises it, the shortest
measured, and INT1 5; each drops at once when its request is cleared or masked
(`src/ee/ee_interrupt_delay.h`). The probe's polls then see 64 of 64, as on the console. That
INT1's way is so much shorter than INT0's while the polls behave alike suggests the console's
slow uncached loads play a part.

### What the emulator charges

**The reference** charges everything above through the interpreter, by `src/ee/ee_timing.h`:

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

`scripts/ee-timing` holds it to the console: of the 97 tests, 80 come within a cycle a round or
5%, whichever is more. The other 17 are the two effects it leaves out, the SYNC.P fetched before
a loop and the even-aligned chain.

**The playable emulator's JIT** charges an estimate from the same rules: each block's cost is
worked out once, as it's compiled, by running its instructions through `ee_timing.h` with every
register ready and every access hitting the caches. So it has dual issue, fetch by doublewords,
the latencies within a block and the taken-branch bubble, but no cache misses, and no pairing
across blocks. What memory, devices and HI and LO wait, it charges as it runs, through the
interpreter's untimed path. Loads wait by region:

| What | Cycles, all told |
|---|---|
| A load from a register: the GS's | 84 |
| the GIF's | 16 |
| any other | 10, as INTC's, the timers', the DMAC's and SIF's |
| A load through kseg1, or a TLB page marked uncached | 30 |
| A load through a page marked uncached-accelerated | 39 for the first word of a 64-byte line, 1 for each after it |

Everything else that waits is charged by `ee_timing.h`'s own rules, on its scoreboard (since
2026-11-21; before, the untimed path had rules of its own, which made each MULT wait for the
last one's result):

- **HI and LO:** MFHI, MFLO, DIV, MADD and the like wait for the last MULT's or DIV's result, 3
  cycles after a MULT, 4 after MMI's, 37 after a DIV. A MULT doesn't wait for it.
- **The multipliers:** a MULT, MADD and so on waits for its pipe, busy for 2 cycles after each.
  MULT1 and MADD1 have a pipe of their own.

Compiled code runs MULT, MULTU, MULT1, MULTU1, MFHI, MFLO, MTHI and MTLO itself, checking the
same scoreboard as it goes, and hands one to the interpreter only when it would wait, so the two
paths give the same times.
- **Stores to uncached memory** wait for the bus, 6 cycles after the last. Compiled code hands
  them, like uncached loads, to the interpreter. Stores to uncached-accelerated memory stay in
  compiled code, uncharged: they rarely wait, as the buffer gathers them, and handing out the
  50 million a minute of Sonic's level cost a fifth of its speed.

A wait is spent before the next instruction, as the console's pipeline would, so an interrupt or
the end of a slice falls where it would however the run is cut. Against the console's
`ee-timing` answers the JIT is within 0.1 cycles a round or 10% on 65 of 97 tests (53 before
the rules above), against the reference's 86; most of the rest are misses, and pairing across a
block's end. It runs as fast as the JIT did
untimed. An exact timed JIT was built first (69c54c9, d81a800), held to the interpreter
instruction for instruction, and ran at a quarter of the speed. `--unit-costs` charges a cycle
an instruction instead, for checking the JIT's work against the interpreter's.

**Registers no manual names.** The emulator reads the unnamed registers as zero, which the BIOS tolerates.

## Open

- **Why a load's value is caught two instructions late in a straight line and none after a
  delay slot:** two cases measured, taken as they are. It may go by the pairs the core issues
  and not by a count of instructions.
- **An interrupt from the INTC with no handler added:** the kernel prints "# INTC(2) Handler
  does not exist." and, in the emulator, reaches a `break` at `0x80000dc0` and goes no further.
  Found with ps2mcp's `pad_test`, which enables the vertical blank before adding its handler
  ([ps2mcp-target.md](../ps2mcp-target.md)). What a console does there hasn't been asked: a
  probe of it could hang.
- **Whether a write to Cause reaches CE, BD2 or EXC2,** and what the performance counters'
  second-level exception sets there.
- **What the registers no manual names do,** and the block at `0x1A000000`.
- **How long a SYNC.P fetched before a loop holds it:** 4 cycles a round for loads, SYNC, MFC0
  and `add.s`, 3 for a chain of loads, 2 for a chain of `addu`, nothing for NOPs.
- **Why a loop of 16 dependent `addu` costs 19 cycles a round when it starts on a doubleword,**
  and 17 when it doesn't, when loads and NOPs follow the fetch rule.
- **How long the EE waits on a scratchpad transfer** when it touches the DMAC, not charged.
- **The JIT's timing,** short of the reference's: misses, pairing across blocks, stores to uncached-accelerated memory, uncharged in compiled code, and
  loads of it, which the untimed path charges by a rule of its own.
- **Games' EE work measured with the reference's timing.** An earlier instrument's estimates are
  in [history/ee-cost-model.md](../history/ee-cost-model.md).
