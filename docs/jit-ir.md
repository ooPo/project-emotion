# The JIT's IR

A design, 2026-11-24, for step 3 of M9's plan: an intermediate representation between decoding
guest code and generating host code. It's built: the EE's and the VUs' JITs both write the IR
(`src/jit/`), with x86-64 and AArch64 back ends, the second run only under qemu so far. "Progress"
and "Stage 6, progress" record each stage as it went; traces (stage 4) and the pass that keeps
values across a block (stage 3) were measured and not taken. The text before them is the design
as written. It serves two ends, which Naomi
set: the emulator must run on AArch64, and it must get faster.

## Why, as measured

The EE JIT turns guest code straight into x86-64 with its own emitter (`src/common/x64_emitter.h`,
`src/ee/ee_jit.cpp`, 1,800 lines), and VU1's JIT does the same (`src/vu/vu_jit.cpp`, 1,400). An
AArch64 port of either would be a second JIT. An IR makes it a second back end: the decoding, the
timing, the call-outs and the linking are written once.

For speed, the profiles of 2026-11-24 say an IR's better code alone won't do much. On the EE's
thread:

| | Tekken Tag's fight | Shadow of the Colossus's opening |
|---|---|---|
| compiled code | 17% to 18% | 2.5% |
| the interpreter, for call-outs and stepping | about 13% | about 16% |
| going from block to block | 7.5% | 12.7% |
| instructions in a block, on average | 4.3 | 5.3 |

What costs is leaving compiled code: for the next block, a billion times in SotC's scene, and
for the interpreter, tens of millions of times for COP0, the FPU's branches, COP2 and MMI. So the
IR is also where longer runs of compiled code live: traces through several blocks, registers kept
in host registers across them, and compiled forms of what calls out today. In the scenes the
domains take turns (discoveries, "Two threads that take turns"), and the EE runs alone for 23%
to 27% of SotC's and GT4's runs, which is the most a faster EE gives them; Tekken Tag's EE is
its limit outright.

## What must stay true

Everything the JIT promises now, which the tests hold it to:

- **The same results as the interpreter.** `jit_test`'s random programs, with unit costs,
  compare every register and memory; the probes' `--jit`, `check-system --jit` and the
  benchmark's frames hold whole runs to it.
- **Fixed costs.** A block's cycles come from `ee_timing.h` when it's compiled, as the playable
  layer's timing. A trace charges exactly what its blocks would, one after another, so that it
  changes how fast the emulator runs and nothing else.
- **Runs stop where they would anyway.** A run's target can fall anywhere, and must not change
  what runs: a block runs whole or not at all, with shorter copies for a slice's end, and may
  pass the target once to finish (`pass()`). The cut-run test holds this. A trace may stop only
  at its blocks' boundaries, and at each it checks what a link does now: that the run has the
  next block's cycles and that Count won't reach Compare.
- **Call-outs as they are.** An instruction handed to the interpreter goes with the cycles not
  yet reported and those the block has left, and returns whether the block may carry on; one
  that leaves a stall, an interrupt or a poll loop armed ends it.
- **Code that changes.** Writes to a page that code was compiled from forget its blocks
  (`watched_write`), and a trace is forgotten with any block it took in.
- **The reference doesn't use it.** `--reference` interprets, as now.

## The shape

    guest code ── front end ──► IR ── passes ──► back end ──► x86-64 or AArch64
                 (per guest)                     (per host, through AsmJit's Assembler)

**The front end** decodes a block, or a trace of them, with the decoder the interpreter uses,
and writes IR. It knows the guest: what each instruction does, its cost from `ee_timing.h`, which
instructions call out and why. It knows nothing of the host.

**The IR** is a list of operations on numbered values, each of 32, 64 or 128 bits, in straight
runs that end at an exit. Guest registers are read and written by explicit operations, so that a
later pass can keep them in host registers. Its operations are few:

- arithmetic, logic, shifts, compares and selects on values, as MIPS and MMI need them;
- guest register reads and writes, of the GPRs, HI and LO, the FPU's and COP0's;
- a memory access, with the fast-page lookup the JIT makes now and the interpreter behind it;
- a guard: a condition that sends the rest to the interpreter, as an overflow or an unusable
  coprocessor does now;
- a call-out, carrying the instruction, the cycles so far and those left;
- a direct call, for the FPU's and VU0's arithmetic that runs without the interpreter;
- an exit, to a fixed address or one in a value, with the cycles it charges and its link.

Each operation keeps the cycles counted through it, as `Costs::through` does now, so that any
exit or call-out knows what's unreported.

**The passes** start with what pays: keeping guest registers in host registers within a trace
and writing them back at exits, call-outs and guards, which are the only places anything else
reads them; and dropping writes that are overwritten before anything reads them. More waits for
profiles.

**The back ends** lower each operation to AsmJit's Assembler for their host, with the state,
the JIT, the cycles reported and the fast-page tables in fixed host registers, as R12 to R15 and
RBX and RBP hold them now, so that blocks still jump straight into one another. AsmJit's
Compiler allocates registers itself, but within a function, and blocks aren't functions; the
IR's own allocation is a simple linear scan over a trace. AArch64 has twice the registers for
it. AsmJit is already pinned for the link routines (`src/ee/ee_link.cpp`), and has both
assemblers in the version Debian packages.

## Traces

A block ends at its first branch. A trace goes on through the branch when its target is fixed:
J and JAL, and a conditional branch's likelier way, with an exit for the other. Where it goes
through a block boundary it checks, inline, what a link checks through a call now; failing that
it leaves as a block's end does. The trace's cost on each path is its blocks' costs added up,
each worked out as that block alone is now, so it charges what chained blocks would.

Which way a conditional branch usually goes, and which blocks are worth joining, comes from
counting at run time: a block that has run some number of times is compiled again as the head of
a trace. What to count, and when to recompile, is the first thing to measure (below).

JR's targets aren't fixed, but returns are most of them: a trace can test the target against the
address a JAL in the same trace left, and exit the usual way when it differs.

## The host

AArch64 brings its own needs, which the back end and the code buffer meet:

- **Writing code.** macOS maps JIT memory with `MAP_JIT` and switches it between writable and
  executable per thread (`pthread_jit_write_protect_np`); Linux allows a writable, executable
  mapping, or two mappings of the same pages. Either way the instruction cache is flushed after
  writing (`__builtin___clear_cache`), which x86-64 doesn't need.
- **Unwinding.** The x86-64 JIT registers unwind information so that a C++ exception thrown from
  a call-out can pass its frames. AArch64 needs its own, or call-outs that never throw through
  compiled code.
- **Floating point.** VU1's fast arithmetic relies on the host rounding toward zero and flushing
  denormals, set in MXCSR; on AArch64 it's FPCR's RMode and FZ bits, with the same effect. The
  EE's FPU instructions are C++ either way.
- **Everything else** is the same: both are little-endian, take unaligned accesses, and each
  domain runs compiled code on one thread, with the clock's messages between them in portable
  C++.

Without ARM hardware, the AArch64 back end can be tested on this machine by building the tests
for AArch64 and running them under `qemu-aarch64`, which the JIT's tests need no more than.

## Testing

The tests that hold the JIT now hold the IR: `jit_test`'s random programs against the
interpreter, the cut-run test, the probes and `check-system` with `--jit`, and the benchmark's
frames, each on both back ends. Two more help:

- **An IR evaluator**: a few hundred lines of C++ that run IR directly, so that the front end
  and the passes can be tested against the interpreter without either back end, and a back end's
  fault is told from the front end's.
- **Each back end against the evaluator**, on random IR.

## In stages

Each ends with every test passing and the benchmark's frames the same, and each is worth having
alone:

0. **Measure.** How often each block follows each other, how many of SotC's and Tekken Tag's
   blocks a trace could take in, and what that would save in leaving and entering blocks. This
   decides how much traces are worth before anything is built.
1. **The IR, its evaluator and an x86-64 back end** that does what `BlockCompiler` does now,
   instruction for instruction, replacing it. No faster: the point is the same results through
   the new path.
2. **The AArch64 back end**, tested under `qemu-aarch64`, then on hardware.
3. **Registers kept across a block**, and then a trace.
4. **Traces**, as stage 0 says they pay.
5. **Fewer call-outs**: compiled COP0 moves, FPU branches, MMI and DIV, each where the counts
   say it's worth the code.
6. **VU1's JIT** on the same IR, with 128-bit vector operations for its arithmetic, and then the
   old emitter goes.

## Stage 0, measured

2026-11-24, with every link turned off so that each move from block to block went through
`chain()` and could be counted (a probe, since removed), in the benchmark's scenes, each frame
the same as with links:

| | Tekken Tag | SotC | GT4 |
|---|---|---|---|
| block to block, in the scene | 1,544M | 1,027M | 317M |
| through `run()`, the interpreter between | 2% | 20% | 15% |
| ending at a conditional branch | 36% | 54% | 52% |
| at JR or JALR | 31% | 20% | 17% |
| at J or JAL | 30% | 17% | 13% |
| at a page's end or the longest block | 2% | 2% | 10% |
| at an instruction that ends a block for the interpreter | 0% | 6% (MTC0, ERET, SYSCALL) | 5% (BC1F, BC1T, BC1TL) |
| JR to the address after the last JAL | 96% | 84% | 76% |
| a trace could take in: fixed targets, and conditional branches one way 90% of the time | 65% | 70% | 55% |
| the same, with every such return | 95% | 86% | 66% |
| from the 100 hottest blocks | 96% | 84% | 38% |

Most of SotC's predictable branches go one way 90% to 99% of the time, as loops do, which a
trace keeps as a loop with an exit. GT4's FPU branches end blocks now, which stage 5 compiles.

What the moves cost, from profiles of the EE's thread: going between blocks in C++ (`chain()`,
`run()`, `find_block()`, the fast pages and the link epoch) is 7.8% of it in Tekken Tag, 10.8%
in SotC and 9.8% in GT4, against 20%, 2.5% and 2.2% in compiled code and the link routines. The
threads of SotC and GT4 wait half the time, so it's about a fifth of their EE's work. Traces that
take in two thirds of the moves would save most of that and the link routines' share besides:
something like 5% to 10% of the EE's work, before registers kept across them. Worth building,
after stages 1 to 3, and not alone a large gain; the call-outs of stage 5, and SotC's 20% of
moves through the interpreter, matter as much.

## Progress

**Stage 1, 2026-11-24, done.** `src/jit/ir.h` holds the IR; the EE's front end is `IrBuilder` in
`ee_jit.cpp`; `src/jit/ir_x64.cpp` is the x86-64 back end, through AsmJit, with values that
outlive a call in eight slots the trampoline sets aside, and a compare fused into the guard, exit
or select that tests it; and `src/jit/ir_eval.cpp` runs IR without a back end. The old compiler is
gone, 900 lines with it. `jit_test` runs every test compiled and evaluated, and every check
passes and every benchmark scene ends on the same frame.

*Since 2026-11-27,* a group's end isn't a call to the allocator: what lives past a group stays in
its register, which nothing inside the group may take, and the fallback, which is rarely taken,
keeps those registers in free slots round its call (`Allocator::begin_group`, `end_group`, `keep`
and `restore`, in both back ends). A group first frees five registers and four vector ones for
its own use, spilling others on the way both take. Before, every such value went to a slot when
made and was reloaded at each use (granularity.md, "The allocator, looked at").

Building it found SotC and GT4 filling the code buffer every few seconds, mostly with the shorter
copies of blocks made for a slice's end, and compiling everything again each time; 256 MB rather
than 64 MB made them 6% faster with either compiler. Through the IR the scenes run 0% to 3%
slower than with the old compiler: AsmJit encodes an instruction several times more slowly than
the old emitter did, which shows in Disgaea's short scene, which compiles 28,000 blocks in four
and a half seconds, and the heavy scenes are level. Exits share their slow way through `chain()`,
which cut each from twenty instructions to seven, and keep their link check inline, which Tekken
Tag's billion and a half moves between blocks needed.

**Stage 2, 2026-11-24, on Linux.** `src/jit/ir_a64.cpp` is the AArch64 back end and
`src/ee/ee_link_a64.cpp` the EE JIT's entry, exit, link checks and unlinked path for it, with the
liveness, fusing and spilling both back ends share in `src/jit/ir_liveness.cpp`; the x86-64
routines are AsmJit's now too, and the EE JIT no longer uses the old emitter, which only VU1's
JIT does. On AArch64 the float mode is FPCR's, the clock's spins yield, written code is flushed
to the instruction cache, the unwind information describes its frame, and VU1 is interpreted.
The `arm64` preset cross-builds with Debian's `g++-aarch64-linux-gnu` and its arm64 libraries,
fetching Catch2, whose package can't sit beside the host's, and runs the tests under
`qemu-aarch64`: every test passes there, the JIT's random programs and cut runs among them, the
first time they ran. `backend_test` also holds both back ends to compiling random blocks of every
operation. Still to come: macOS, whose code memory is `MAP_JIT` and switched between writing and
running per thread, and its unwinder; and measuring on ARM hardware, which qemu can't.

**Stage 3, 2026-11-24, begun, and held for stage 4.** A pass that kept the state's values in
values across a block, forwarding loads and dropping stores overwritten unseen, made Sonic 5%
faster and the rest no faster, as stage 0 foretold for compiled code alone, and changed SotC's
frame. Not by its own fault: values kept longer needed more than the eight registers, the back
end gave up on such blocks, and the interpreter ran them, charging their cycles otherwise, which
shifted SotC's timing enough over many blocks to change what it drew. The back ends now put a
value the current operation doesn't use into a spill slot, sixteen of them, when they run out of
registers, and `backend_test` gives them blocks that need it; a block they can't compile at all
would still go to the interpreter, which nothing now reaches. The pass waits, in
`experiments/stage3-pass`, for traces, where values cross blocks rather than going back to the state at
each, to give it a measured reason.

**Stage 4, 2026-11-24, deferred.** Counting why moves between blocks went through `chain()`
rather than a link found most of SotC's (196 million of 235 million) failing on the link epoch,
which every change of the translation's context moved on, and SotC's code goes in and out of
exceptions 40 million times in its scene. The epoch is now the context under a generation that
counts everything else, so a link made in a context holds again on coming back to it: SotC's moves
through `chain()` fell to 42 million and GT4's from 87 to 48 million, and the scenes ran 1% to 3%
faster. After that, the link routines are 3.6% of Tekken Tag's EE thread and 4.3% of SotC's
(perf names them "ee routines"), which is about what traces would take back, with some of the
C++ around them: 2% to 5%, for trace heads, predicted returns and branches, and forgetting
across pages. What's left going through C++ is mostly what traces wouldn't touch: SotC's 36
million stops at MTC0, slices' ends and reads of other domains. So stage 5 comes first, and
traces wait for profiles that call for them.

**Stage 5, 2026-11-24, done as far as it pays.** Blocks now run MMI instructions, ADD, SUB,
DADD and DSUB, COP2's moves and the SA moves themselves, which FFX's scenes handed to the
interpreter over a hundred million times each, and they run 3% to 4% faster. COP0's moves came
next (SotC's exception handler reads Status, EPC and Cause and writes EPC sixty million times),
and compiling them made SotC under 1% faster: a call out costs a few nanoseconds, so only counts
in the hundreds of millions show. That work waits in `experiments/stage5-cop0`. A profile after it found
nothing on the EE's thread in SotC or GT4 left to take: blocks missing the cache of recent blocks
(17% of GT4's lookups) went to 5% with a cache eight times the size, and the speed stayed the
same. Those scenes take turns between the EE and the graphics domain, and the EE's work is a
fraction of the turns; the FPU's branches, LDL and LDR and the rest waited for a scene that
needed them, and were compiled on 2026-11-30, the branches in the realtime machine only
(speed.md, "The EE's stage in Gran Turismo 4"). VCALLMS, the most called out of all, starts VU0's microprogram, which is the work itself.

## Traces, the design, 2026-11-27

By then a link's own work was most of what going between blocks cost: Tekken Tag runs about 1.5
billion blocks in 20 guest seconds, 95% of them linked straight on, and the link routine was 8%
of its EE's thread, after its counting (2% to 3.5%) was made optional (testing.md). A trace runs
the next block's code in line where its target is known, so the call into the routine and its
return go, and the checks it makes are made in line, where the host predicts them by site.

**What stays exact.** Every block in a trace is compiled as it is alone, from the same items with
the same costs, and charges what it charges alone; between two of them the trace makes, in line,
the checks a link makes (link_check in ee_link.h): that Count won't reach Compare during the next
block, counting the cycles carried, and that the run has the next block's cycles. Failing either,
it leaves as the first block's exit would, through the link or to run(), so a trace stops exactly
where chained blocks would, and the cut-run checks hold it as they hold links. Its blocks' cycles
are counted on from one to the next as a link carries them (R14). A write to any page a trace took
in forgets it, as a block's does, and a trace is kept under its first block's address, in place of
that block.

**Which blocks.** A block that has run often enough, counted where the run looks it up, is built
again as the head of a trace, which follows its successors while they're known:

1. **T1: fixed targets.** Through J and JAL, and a block that ends at a page's end or its length,
   to the next address. A block that ends for the interpreter, at JR or JALR, or at a conditional
   branch ends the trace. Stage 0 put J and JAL at 30% of Tekken Tag's moves and 13% to 17% of
   SotC's and GT4's.
2. **T2: conditional branches' likelier way,** counted at the head's run, with an exit for the
   other: 36% to 54% of the moves, most going one way 90% of the time or more. A branch back to
   the trace's own start is a loop, with the checks at its head.
3. **T3: returns.** JR to the address after the trace's last JAL, tested in line, leaving the usual
   way when it differs: most of JR's 17% to 31%.
4. **T4: values across blocks.** The pass held in `experiments/stage3-pass`, which keeps the state's
   values in host registers and drops stores overwritten unseen, now across a trace's blocks.

**Held by:** the JIT's tests (random programs, the interrupt between linked blocks, cut runs),
which gain traces of each kind; every frame hash, `=1`, `=cut` and `=interp`; and the speed
measured after each stage, kept if it pays as anything else does.

**T1, built, 2026-11-27.** A block compiled whole joins, at compile time, the blocks it leaves for
through J or JAL, its page's end or its length, on its own page, up to eight, with the link's
checks between them in line and `Rebase` carrying the cycles (`EeJit::join`); a trace too big to
compile is its head alone. Every test, check (`=cut` and `=interp` among them) and benchmark frame
is the same, so it's exact; and it gains nothing alone: Tekken Tag 128.8% of real speed against
130.5%, the rest as they were. Of Tekken Tag's 45,741 blocks compiled, 1,952 head traces, taking in
4,434 blocks: J's and JAL's targets mostly lie on another page or begin blocks reached from
elsewhere, and conditional branches, which T1 doesn't follow, are most of the moves. Kept as the
ground T2 and T4 build on, as VU1's regions were for their stages.

**T2, measured and not taken, 2026-11-27.** Traces followed conditional branches too: the way
guessed static, back taken and forward not (a branch back to the trace's own start still ends it),
swapping the branch's two exits where the guess was the target. Exact, like T1, and slower on
every scene, the more so the more traces took in (the threaded benchmark, two rounds each):

| | SotC | Tekken Tag | FFX ruins |
|---|---|---|---|
| No traces | 47.0–47.3% | 129.7–130.3% | 99.6–100.1% |
| T1 | 46.7–47.3% | 129.3–130.1% | 98.8–99.8% |
| T2, only the way not taken | 45.9–46.0% | 127.9–128.0% | 96.9–97.2% |
| T2 | 44.7% | 125.4–127.7% | 94.4–94.9% |
| T2, taking in only blocks not yet compiled | 45.9% | 129.1% | 98.1% |

Compiling was 1% of SotC's profile, so the cost is in running: every block compiled heads a trace
of up to eight, so a block's code is copied into each trace that reaches it (SotC: 21,901 traces
taking in 99,795 blocks), and taking in only new blocks, which mostly stops the copying, won back
most of the loss but not all. So the in-line checks cost about what the link routine's call did:
what a trace saves is the call, its return and the jump, which the host predicts well, and that is
less than the code it adds. SotC's blocks mostly end at a BNEL to their own start, which a trace
doesn't follow, and loops need a back edge the trace doesn't have. Traces would pay only by doing
more than the link does, as T4 would (values kept in registers across blocks), and only built at
blocks shown to be hot rather than at every block. The diff, with the switches that measured it,
is kept in `experiments/2026-11-27/t2-traces.diff`. T1 was then taken out too
(its diff, with `Rebase`, in `t1-traces.diff` beside it): it gained nothing, and T4 alone wouldn't
pay for traces, as the same pass inside single blocks gave Sonic 5% and the other scenes nothing
(stage 3).

## Stage 6, the design

2026-11-24. VU0's and VU1's JIT (`src/vu/vu_jit.cpp`, 1,360 lines) writes x86-64 through the old
emitter, and is the last thing that does. What it compiles, a block at a time:

- **Blocks** of up to 64 pairs, ending at a branch and its delay slot, XGKICK, the E bit or an
  instruction it doesn't know; a block that branches back to its own start goes round again
  while the budget has room for another pass. Each is an ordinary function, returning the pairs
  run and the next PC.
- **Each pair's timing**: waits for the registers it reads, checked only where a stall can
  happen; Q or P landing when their cycle comes, through a call; the cycle each written lane is
  ready; and the flags, into the history the flag tests read four cycles late, only where a test
  may read them.
- **Lower instructions**: VI's arithmetic, LQ, SQ, ILW and ISW straight to data memory (VU0's
  accesses to VU1's registers through a call), MOVE, MR32, MFIR, MTIR and MFP landing after the
  upper instruction as `step()` lands them, the flag tests inline when the history has their
  entry, the branches, and calls for DIV, SQRT, RSQRT, WAITQ, WAITP and the rest.
- **Upper instructions**: ADD, SUB, MUL, MADD and MSUB with their flags, MAX, MINI, FTOI, ITOF and
  CLIP, as SSE instructions doing exactly what `arithmetic_fast` does with intrinsics, converting
  to the host's form only lanes not known to be in it; the rest through a call.

What the IR needs for it, beyond what the EE's blocks use:

- **128-bit values**, and the lane operations the arithmetic is made of: loads and stores of
  them, from the state, from host addresses and from constants; AND, OR, XOR and AND-NOT; the
  four lanes' float add, subtract and multiply in the host's float mode; float compares for
  equal and not equal; 32-bit lane compares for equal and greater, subtraction and arithmetic
  shift; a shuffle by a constant and a broadcast of one lane or of a 32-bit value; conversions
  to and from integers, truncating and saturating, as FTOI needs, which the x86-64 back end makes
  with the fix-up the JIT has now and AArch64's FCVTZS does alone; and a lane mask, four bits in
  the VU's order.
- **A loop** back to the block's start, which no value outlives.
- **An exit that returns a value**, through routines of the VU's own that set up and leave its
  frame, as the EE's enter and exit do: the registers in one fixed host register, the core in
  another, data memory where the fast pages are for the EE. The cycle stays in memory, which
  the JIT keeps in R13 now; a pass can keep it in a register later if it shows.
- Groups as the EE's are, for a flag test that falls back to a call when its history entry
  isn't there.

The host's float mode is what makes the arithmetic the PS2's: rounding toward zero, and
denormals flushed going in and coming out. MXCSR and FPCR give the same results here. With
rounding toward zero, a result is denormal before rounding exactly when it is after, so it
doesn't matter that x86 flushes after rounding and AArch64 before; an overflow gives the largest
finite value on both; and operands in the host's form are never infinite or NaN, so neither
host's NaN rules come in.

In stages, each ending with every test passing and every frame the same:

1. **The vector operations** in the IR, the evaluator and the x86-64 back end, with
   `backend_test` holding the back end to the evaluator on random vector blocks.
2. **VU blocks through the IR on x86-64**, replacing the old compiler, at the same speed; then
   the old emitter goes.
3. **AArch64**: `arithmetic_fast` in NEON as well as SSE, so that ARM's interpreter has the fast
   floats too and gives x86-64's results bit for bit, then the vector operations in NEON and VU
   blocks compiled there, tested under qemu, with the fast-float test no longer x86-64's alone.

## Stage 6, progress

**Step 1, 2026-11-24, done.** `ir.h` has the vector operations, `ir_eval.cpp` runs them lane by
lane in C++, and `ir_x64.cpp` lowers them to SSE2, with fourteen XMM registers for values, XMM14
and XMM15 for working, and sixteen sixteen-byte slots in the frame for vectors that outlive a
call, as no XMM register survives one. `backend_test` runs 2,000 random blocks of them, compiled
and evaluated in the PS2's float mode, from floats of every size and none infinite or NaN, and
holds every word they leave to be the same; breaking FTOI's fix-up, a compare, a shift or AND-NOT
each fails it. AArch64 declines vector blocks until step 3.

**Step 2, 2026-11-24, done.** `vu_jit.cpp` writes IR now, pair for pair what it wrote as
x86-64 before, and the old emitter is gone; the IR and its back ends are a library of their own,
`ps2_jit`, which the EE and the VUs share. A block is a function again through routines the back
end assembles for such guests (`assemble_function_routines_x64`), returning its next PC with
Return, and goes round with Repeat; the cycle stays in the registers, read once a pair until a
call may move it; a branch's target, the pairs run and a lower instruction's waiting result live in
a frame at the head of the code buffer, with the arithmetic's constants, all reached relative to
RIP. Flag tests, Q and P landing and VU0's window onto VU1's registers are groups whose fallbacks
call out. `vu_jit_test`'s random programs hold it to the interpreter, as they held the old
compiler, and breaking CLIP's flags or the operands' conversion fails them.

The first build was 4% to 15% slower. Three things brought it back and past: SotC loaded the same
microprograms again and again, so that 99% of its 100,000 compiles in the scene were of code it
had compiled before, and each start now keeps the blocks of its last eight programs; the back
end folds a constant offset into the access that uses it, reaches constants near the code
relative to RIP, puts a group's fallback after the block when it needs nothing in a register, and
lets a select keep its operand's register; and a lane mask is a shuffle and MOVMSKPS. Every scene
is as fast as before or faster, Katamari 5% and Tekken Tag 4%, with every frame the same.

**Step 3, 2026-11-24, done under qemu.** `arithmetic_fast` is written with the compiler's vector
types rather than SSE's intrinsics, which makes it SSE on x86-64 and NEON on AArch64, so ARM's
interpreter has the fast floats too, and the fast-float test runs on both. `ir_a64.cpp` lowers the
vector operations to NEON, in V16 to V29 with V30 and V31 for working, where FCVTZS limits FTOI's
integers itself and a lane mask is the signs' bits summed; it has Return and Repeat and its own
routines for blocks that are functions; and the VU JIT is on for AArch64. Under
`qemu-aarch64` the random vector blocks match the evaluator word for word, VU blocks compile
without falling back, and `vu_jit_test` holds them to the interpreter, fast floats and exact;
swapping AND-NOT's operands fails both. On ARM hardware, still to come, the speed is unmeasured.

**Consolidated, 2026-11-25.** With both guests and both hosts through the IR, what each had
written for itself is now shared in `src/jit/`: `CodeBuffer` maps every JIT's code, places
blocks, flushes the instruction cache and registers the frame's unwind information, which VU
blocks had lacked, so that an exception from a VU call out couldn't pass through them;
`ir_allocator.h` is the register allocator both back ends derive from, naming their registers
and how to move, spill and reload them, where each had its own copy of the rest; the EE's routines
are the shared way in and out with its link checks after them; and `ir_runtime.h` and
`ir_host.h` hold what the back ends share and which one the host uses, as `Runtime`, `Routines`,
`Placed` and `HostBackend`, rather than names that said x86-64 for both.

## Decided

Naomi, 2026-11-24:

- **Both AArch64 hosts**, macOS on Apple silicon and Linux, so code memory is written both ways
  above.
- **`qemu-aarch64` for now**, with hardware testing when there's hardware.
- **VU1's JIT after this work**: stages 0 to 5 are the EE's, and stage 6 follows them.
- **Fast floats on AArch64 too** (stage 6): NEON as well as SSE, in the interpreter and the JIT.
