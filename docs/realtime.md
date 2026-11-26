# Towards real time

A design, 2026-11-25, for the playable emulator to run the heaviest scenes at the console's speed
without giving up what it's held to. Nothing here is built yet. It starts from measurements, as
[jit-ir.md](jit-ir.md) did, because the last round of small changes showed that guesses about
where the time goes were wrong more often than right.

## Where it stands

The benchmark's scenes, threaded, on the Ryzen 7 5700X with drawing on the RTX 4060 Ti:

| Scene | Speed |
|---|---|
| Disgaea's battle demo | 450% |
| Sonic's Green Hill | 340% |
| Tekken Tag's fight | 112% |
| Katamari's first level | 100% |
| Final Fantasy X's film | 91% |
| Final Fantasy X's ruins | 80% |
| Gran Turismo 4's race | 43% |
| Shadow of the Colossus's opening | 38% |

The goal is the last four at 100% or better, and nothing that's there now falling below it.

## The ceilings, measured

On one thread (`--one-thread`), each domain's running time is its own work, with no waiting in
it. A domain can't run faster than the guest time over that work, whatever the others do, so
these are ceilings: the speed each would allow if everything else were free. Twenty guest
seconds of each scene:

| Work | SotC: host seconds | SotC: ceiling | GT4: host seconds | GT4: ceiling |
|---|---|---|---|---|
| The graphics side (VIF1, VU1, the GIF) | 45.0 | 44% | 34.9 | 57% |
| Drawing (the GS's primitives set up for the GPU) | 34.1 | 59% | 38.8 | 52% |
| The EE | 29.4 | 68% | 27.0 | 74% |
| The GS | 11.3 | 177% | 15.1 | 133% |
| The IOP | 2.5 | 790% | 3.2 | 630% |

So there are three limits, not one. Freeing the graphics side alone stops SotC at the drawing
thread's 59%, then the EE's 68%. GT4's drawing is already lower than its graphics side. Real time
needs all three past 100%: the graphics side by 2.3 times in SotC, drawing by 1.9 times in GT4,
the EE by 1.5 times in SotC.

## Where each one's time goes

Threaded profiles, by `scripts/profile-scenes`, as shares of each thread's samples. (Until
2026-11-25 the script added perf's rounded percentages, which lost compiled code without symbols
almost entirely: VU1's showed as 1% of the graphics thread. It now counts samples.)

**The graphics side:**

| | SotC | GT4 |
|---|---|---|
| VU1's compiled code | 32.7% | 21.9% |
| Waiting | 15.9% | 23.3% |
| VIF1 | 15.2% | 6.4% |
| VU1 going in and out of compiled code, finding blocks, XGKICK | 10.6% | 8.5% |
| Messages between domains | 6.4% | 14.1% |
| The GIF | 5.1% | 7.9% |
| The scheduler | 4.5% | 4.0% |
| VU arithmetic called out | 0.9% | 4.2% |

Data moves a quadword at a time. In SotC's 20 seconds the EE sent VIF1 177 million quadwords and
the GIF sent the GS 281 million register writes, each an item of its own, about a dozen to a
message. Arrivals cut the graphics side's run into 14 million pieces in SotC and 22 million in
GT4, four in five shorter than 64 EE cycles; the EE's are 1,300 cycles long.

**Drawing** mostly waits for the GPU. Timed by the kind of job, on one thread:

| | SotC | GT4 |
|---|---|---|
| The drawing thread's work | 36.1 s | 39.8 s |
| CLUT loads | 0.1 s | 23.8 s |
| Tasks: display lines and counting pictures | 13.4 s | 2.0 s |
| Draws: setting primitives up and batching them | 16.8 s | 9.1 s |
| Of all of it, pages read back from the GPU | 11.7 s, 833 times | 21.4 s, 121,000 times |

A read back finishes the batch and waits for the GPU to finish everything before it, then copies
the pages. GT4 loads a CLUT from pages the GPU has drawn about 100 times a frame, at 177 µs a
time. SotC's are the display: the first line composed after a frame's draws brings the whole
displayed buffer back, 14 ms of waiting, for a picture only the host sees. Setting primitives up
on three more threads was tried: the helpers took most of it, and the drawing thread's work
didn't change at all, 39.0 s for GT4 and 34.8 s for SotC.

**The EE**, of its work (its thread less waiting): in SotC, compiled code 26%, the interpreter
26%, going from block to block 15%; in GT4, compiled code 24%, block to block 16%, messages 13%,
the interpreter 12%. The interpreter is there for COP0 (44 million MFC0s, 37 million MTC0s and
10 million ERETs in SotC's 20 seconds, which spins through the kernel when it has nothing to do),
syscalls, and the FPU's and COP2's branches.

## What must stay true

From [layers.md](layers.md), which already gives the playable emulator room for this:

- **The work is exact.** Registers, memory and VRAM come out as the reference's would from the
  same inputs. Fast floats stay within their bound.
- **The time may be approximate,** within limits: cheaper timing models and less frequent
  synchronisation are allowed, but waits games poll for stay close to the reference's, and every
  shortcut can be turned off.
- **Determinism.** The same result with any number of threads, held by `=1` and `=cut`.
- **The reference doesn't change** to make the playable emulator faster.
- **Held by outcomes.** Where the playable emulator's timing moves, its own frame hashes are
  recorded again; it stays held to the reference by `~ref`, `scripts/outcomes` and the census,
  and to the console by the probes.

## The changes

In the order they'd be done: the contained ones first, each measured against its ceiling.
Step 1 was first written as setting primitives up on more threads, from a profile that showed
setup as half the drawing thread; timing its jobs showed the waits instead.

### 1. Drawing without waiting for the GPU

- **The display read back without waiting.** The pages a frame's display shows are copied on the
  GPU, in order with the draws, into a buffer the CPU reads when the copy is done; the lines are
  composed from that copy, and the pictures counted, then. They show exactly what they do now,
  later in host time, and the drawing thread carries on meanwhile.
- **CLUT loads on the GPU.** A CLUT loaded from pages the GPU has drawn is read there, into the
  batch's CLUTs, by the same decoding as `load_gs_clut`, rather than bringing the pages back.
  The CPU's copy of the CLUT is needed only when a draw falls back to the CPU, which brings
  everything back first anyway.

Both keep every result: the same pages are read at the same point among the draws, only by the
GPU or later. With the waits gone, GT4's drawing would come to about 18 seconds of its 20, just
past the console's speed, and SotC's to about 24, still short of it: SotC's draws themselves,
16.8 seconds, would be next. Setting primitives up on more threads may count then, where today
whatever it saves is spent waiting for the display's read instead. The GPU's own time has to be
measured once the waits are gone.

*Checked by:* every benchmark and system-check frame unchanged, `[vulkan]` tests, `=cut`.

*Done, the display (2026-11-25).* A task that reads pages the GPU drew, or comes after one that
does, is set aside with a copy of its pages: the GPU's read back after the batch so far, without
waiting, and the CPU's copied at once. The lines of a picture share one copy until something is
drawn or written over its pages. The set-aside tasks run in turn as their reads land, and count
as done only then, so `settle()` and `finish()` still wait for them. SotC's drawing went from
36.1 to 27.2 seconds of its 20, a ceiling of 74% where it was 59%; the drawing thread is less busy
in every scene, Sonic's from 47% to 27%; every frame is the same. The first version took a copy
for nearly every line, 314,000 of them, as a copy was given up once its tasks had run: it now
stays the latest until another takes its place. GT4's drawing, held by its CLUT loads, is as it
was.

*Done, CLUTs (2026-11-25).* A CLUT load that reads pages the GPU drew, or a 4-bit load whose
other entries are in a CLUT loaded there, runs on the GPU (`shaders/clut.comp`, the same reads
as `load_gs_clut`) into a slot of a pool of 1,024; a batch's draws copy it from its slot into
their place for CLUTs before they run. The CPU's copies of those CLUTs are filled in when every
drawn page comes back, since only then does the GS read a CLUT itself, and the CPU's drawing
brings everything back first. GT4's drawing went from 38.2 to 26.7 seconds of its 20, a ceiling of
75% where it was 52%; every frame is the same. Almost all of its 1.15 million loads go to the GPU
now, as its 4-bit loads build on CLUTs that are there, at about 5 µs each to record. What's left
of its drawing is its own work: draws 13.4 s, of which handing batches to the GPU 6.5 s, CLUT
loads 6.0 s, uploads 2.4 s.

### 2. VU1's compiled code

The largest single part of the graphics side. [graphics-domain.md](graphics-domain.md) measured
dropping every flag from compiled arithmetic at 6% to 7%; the IR now makes possible what that
note couldn't: VF registers kept in host registers across a block's pairs, and flags worked out
only where a test, a stall or the block's end can see them, keeping the sticky bits.

*Checked by:* the VU JIT's random programs against the interpreter, the probes' VU suites, the
frames.

*Measured first (2026-11-25).* Turned off, wrongly, to bound them: the flags were 12% of SotC's
graphics work and the per-pair check for Q and P landing 5.5%, 15% together. Flags kept as vector
masks and written only where something could see them saved 0.6%: SotC's VU1 code is branchy,
and nearly every pair is within four of its block's end, whose flags the next block may test.
Its blocks ran 344 million times in 20 guest seconds, nine pairs a run, more than half of them
two or three pairs long: a WAITQ or an FCOR, then IBNE and its delay slot. Each goes back to
`run_cycles()`, finds the next block in `block_at()`, and enters compiled code again, about four
blocks a burst.

*So, first: VU1's blocks linked.* A block's end goes on into the next block's code, within the
same entry to compiled code, when:

- the next block has been found valid at that address since VU1's code memory last changed:
  `block_at()` records each block it hands out, with a count of the writes to the code memory,
  which VIF1's MPG and the EE's port bump, and loading a state too;
- the burst still has cycles left, as `run_cycles()` would see them.

It then takes the budget `run_cycles()` would have given it, the cycles left, so that loops
inside blocks go round as many times as now: the results and the timing are exactly the same,
with fewer trips out of compiled code. VU0's code memory is written straight from the EE's bus,
so its blocks aren't linked. The IR gains a jump to host code, which leaves a block as Return
does.

*Checked by:* the JIT's random programs, `=cut` and `=interp`, every frame unchanged; kept if
SotC's graphics work falls by 5%.

*Done (2026-11-25).* SotC's graphics work went from 44.9 to 41.5 seconds of its 20, 7.7% less,
a ceiling of 48% where it was 44%; GT4's from 34.9 to 33.1. Threaded, SotC runs at 40.8% where it
ran at 37.5%, and Katamari at 105% where it ran at 98%. Every frame is the same, on x86 and, in
the tests, on AArch64.

*Flags and the settle check, again.* With blocks linked, the bounds are 6.5 seconds for the flags,
16% of SotC's graphics work, and 2.6 for the check for Q and P landing, 6%. Flags kept as vector
masks until something can see them saved 1.1%. Not writing the history at blocks' ends at all,
unsafely, saved nothing, and changed the frame: those entries are read. What the bound holds is
each arithmetic instruction's own flags, which the sticky status bits need from every one of
them. Neither is worth its complexity yet.

### What step 3 can reach, measured

VIF1 runs VU1 up to each word's time before taking it (`VuCore::catch_up()`), and VU1's bursts
stop at VIF1's next event, so that a load never sees a write too early. Bounded on SotC, with
VU1's blocks linked, on one thread, frames changing as expected:

| | Graphics work, 20 guest seconds |
|---|---|
| As it is | 41.5 s |
| VU1 caught up once a VIF burst, not each word | 40.1 s |
| Never caught up | 40.7 s |
| Never caught up, and its bursts not stopped at VIF1's events | 39.5 s |

So how the two take turns costs under 5%. The graphics thread's work, less its waiting, is VU1's
compiled code 40% (about 16.6 s), VIF1 20%, going in and out of VU1's code 11%, messages 8%, the
GIF 7%, the scheduler 6%. Real time needs it at 20 s or less: removing every part but VU1's
compiled code and VIF1's unpacking would only just do it. No single change to the data's
movement comes near; it would take many of them, or the work spread over two threads.

### Final Fantasy X

Its two scenes' ceilings are all past real time on one thread: the EE's 133% and 132%, the
graphics side's 198% and 143%. Threaded they run at 92% and 81%, as the EE waits for the graphics
side: traced, it was held behind the graphics side for 5 seconds in the film's 22, a few
microseconds at a time, while the graphics side worked through a frame's bursts. A wider
lookahead changed the number of waits, not their total, as the EE needs the graphics side's work
every frame. So FFX gets faster with the graphics side and the EE, as the other two do.

### VU1's flags, cheaper

Each arithmetic instruction worked MAC and the status flags out with a mask a flag, about 45
operations. The IR now narrows the four flags' lanes into one vector and takes MAC from it at
once (`VNarrow`, `VMaskNibbles`), DEST applies to MAC as a whole, and the status bits come from
MAC by folding each nibble into its lowest bit and gathering them with a multiply. The same bits,
in about half the work: SotC's graphics work went from 41.5 to 39.3 seconds of its 20, 5.1%; the
scene runs at 41.8%, Katamari at 108%, every frame the same.

### The EE: VU0's macro instructions

FFX's EE spends 15% of its work on VU0's arithmetic run as COP2 macro instructions, each a call
to the C++ fast floats, and calls out to the interpreter 19 million times in the film's 20
seconds for VMOVE, VMR32 and VNOP. COP0, parked since stage 5, it reaches 1.2 million times.

The EE's blocks now compile them as VU blocks do: the builder, the constants and the arithmetic
moved from `vu_jit.cpp` to `vu/vu_ir.h`, the builder reaching the registers at a host address,
VU0's, as well as through the state, and VMOVE, VMR32 and VNOP compile to a load, a turn and a
store under DEST. Each still waits, through the interpreter's way, while VU0 runs a
microprogram. With exact floats the arithmetic is still the interpreter's own functions. The
JIT's random programs now include both, with VU0's registers filled and run with fast floats as
well, where they hadn't reached the compiled arithmetic at all.

FFX's EE work went from 15.0 to 13.8 seconds of the film's 20, 7.9%; threaded the film runs at
97.8% where it ran at 92.6%, and the ruins at 88.5% where they ran at 82.4%. Every frame is the
same.

### The EE: what holds it now, and stores that never got a fast page

`scripts/profile-phases` on FFX's film: the graphics side holds the EE 32% of the time, and the
EE runs alone 22%. Alone, a fifth of its work went through C++: 49 million slow memory accesses
in the film's 20 seconds. Counted by instruction and page, 14.8 million were SQC2 and 5.6 million
SWC1 to the scratchpad, and more SQC2 to main memory: plain memory, whose page a slow access
remembers for the next. But `run_memory_access()` took SWC1 and SQC2 for loads, so their pages
went in the table for loads, and every one of them took the slow way again. With them counted as
stores, the film's slow SQC2s went from 23 million to 75,000, its EE work from 13.8 to 13.1
seconds, and the film runs at 100.9% of real speed, the ruins at 90.6%. Every frame is the same.
What's left slow is device registers, which must be: DMA channel 2's, the IPU's and the
scratchpad DMA's.

Still in view for the EE: 11 million delay slots the interpreter runs, 50,000 blocks compiled
during the film (the assembler is 3.5% of its EE alone), and the check that VU0 isn't running,
a call through `std::function` for each macro instruction (2.9%). For the graphics side: OPMULA
and OPMSUB, called out to C++ (3.2% of what holds the EE in the film).

## Thinking larger, bounded

Most of today's changes were worth a few percent, as the graphics side's time is spread over
many small costs of doing everything a word, a pair or a message at a time. Three structural
changes were bounded before any design (the code for each bound is in `build/experiments/`):

- **Compiling VU1's microprograms whole, timing worked out when compiled.** On SotC, with
  everything a whole program could drop switched off at once (flags, the check for Q and P,
  hazards, storing the cycle), the graphics work went from 39.4 to 34.0 seconds of its 20; taking
  operands as in host form saved 1.8 more, and not testing for underflow 1.3. Going in and out of
  blocks is 8.4% of the thread. What a whole program could really drop comes to about 18%: VU1's
  arithmetic, loads and stores themselves are most of its compiled code.
- **Moving data a command at a time.** The graphics thread is VU1's compiled code 40%, VU1 in and
  out 8%, VIF's unpacking 10%, and doing things a word, an item and an event at a time about 34%:
  VIF's loop 11%, XGKICK's sending 7%, messages 6%, the scheduler 6%, the clock's steps 4%. VIF
  taking 512 or 4,096 words an event rather than 32 saved 2.4%: the cost is in the loop over
  words, not the events. Doing a command at once might save half, about 15%.
- **VU1 on a thread of its own, beside VIF1 and the GIF,** as the PS2 runs them. It turns on how
  often VIF1 waits for VU1. SotC runs 8.5 million VU1 programs in 20 seconds, most of 100 to 300
  cycles, VIF1 waits for nearly every one, half the scene, and only 38% of VIF1's words come
  while VU1 runs: on two threads each program would be a hand-off, 400,000 a second, which costs
  more than it saves. GT4's programs are ten times longer, and 78% of VIF1's words come while VU1
  runs: it could gain.

So the first two, about a third of the graphics work between them, help every game that leans
on VU1; for SotC they leave the graphics side short of real time on this host, where its own
game runs VIF1 and VU1 in turn. The third is for GT4, after them.

The first is designed in [vu-programs.md](vu-programs.md).

### 3. Data moved a transfer at a time

The change with the most in it, and the one that moves the playable emulator's timing:

- **DMA to VIF1 as bursts.** A burst goes as one message whose quadwords keep their own times;
  the FIFO holds each from its time. The graphics side is no longer cut at every arrival, and
  VIF1 finds more to do each time it runs.
- **The GIF's writes to the GS as packets,** one message for a packet's writes.
- **VIF1 unpacking a command at a time,** where VU1 isn't running, or where its program can't read
  what's being written. Where it can, VU1 catches up first, as now.

The first two need not move guest time at all, if each quadword still arrives when it does now;
that's to be shown, not assumed, and `=1`, `=cut` and the frames will show it. The third may move
timing within layers.md's limits, and then the playable emulator's hashes are recorded again,
after the outcome checks and the census pass.

*Ceiling:* in SotC, about half of the graphics side's work is the work itself: VU1's compiled
code, unpacking and parsing GIF packets. With all the rest gone, it would run at about 95%, which
is why 2 comes before 3: SotC needs both. GT4's would reach about 140%.

### 4. The EE

- **COP0 compiled** (the parked batch): MFC0, MTC0, ERET and the exception paths, most of SotC's
  interpreter share.
- **The kernel's idle paths skipped,** deterministically, as poll loops are now.
- **Going from block to block:** traces and registers kept across blocks, stage 4 of the IR.
- **Fewer messages,** from 3's bursts: 13% of GT4's EE work.

### 5. Running in real time

Pacing to the display, the sound kept in step, and input from a player. Input recorded with the
guest time it arrived at keeps a session replayable exactly, which keeps determinism.

## Where it stands, 2026-11-26

VU1's programs compiled whole (vu-programs.md) and XGKICK at the console's pace brought, threaded,
of real speed: SotC's opening 42.1% to 44.5%, GT4's race 45.2% to 46.8%, FFX's ruins 90.9% to 96.1%,
its film 100.8% to 105.4%, Katamari 108.3% to 114.3%. Each step was bounded first, and what didn't
reach its bound is in `build/experiments/README.md`.

**Bounded since, on SotC's graphics work, one thread (36.45 s):**

| Switched off, or made coarse, wrongly | Saved |
|---|---|
| VU1's conversions to host form, after the cheaper clamp | about 1.6 s |
| VIF1 in 512-word bursts, VU1 caught up once a burst, PATH1 64 quadwords an event, the GIF 128 | 2.3 s (6.3%) together |
| `Scheduler::now()` and `catch_up`'s test inline | none measurable |

**Who holds whom** (`scripts/profile-phases`, SotC threaded, 10 guest seconds): the EE runs 74% of
the time, 11% of it alone, and is held 26%; the graphics domain holds the EE 30% of its time, runs
alongside it 58% and waits 13%; the GS holds it 10%. With graphics work made free, SotC could reach
about 1 / 0.74 of its speed, near 60%: the EE and the graphics domain are close to balanced, and
real time needs both much faster.

**The EE's own work is diffuse.** Over 20 guest seconds its thread waits 33%; the rest is the
interpreter for what blocks hand it (COP0's moves, ERET, SYSCALL) and slow loads, about 6 to 7%
each, the JIT's dispatch about 10%, DMA, messages and cycles a few percent each. 130 million of its
132 million slow loads are one loop asking whether VIF1's DMA runs (0x10009000, from 0x001c35f4),
which the EE does while it's held: skipping it (`repeating-pass-skip.patch`, 2026-11-13) halved its
blocks and saved nothing. Compiling is 0.98 s of the 20, nearly all after loading the state.

So no one lever is left in SotC: the graphics domain's remaining work is spread over VIF1, the
GIF, PATH1, messages and the scheduler, the most coarser movement could save is about 6%, and the
EE's work is spread as thinly. Further speed means many smaller changes on both sides, or a model
in which the EE runs on while VU1 works, which the console doesn't do and the reference can't.

## Order and stopping points

1, then 2, then 3's first two parts, then 4, each benchmarked: kept if the scene it aims at
gains 5% or more, as with everything else. After each, the ceilings are measured again, since the
limit moves. 3's third part and 5 are decided when the others are in.

## Open

- What the drawing thread's unnamed code is: 5.5% of it in SotC, 16.5% in GT4, without symbols,
  probably the GPU's driver.
- Whether a burst's quadwords can keep their exact arrival times with the FIFO's room and the
  "taken" replies as they are now: the first thing to settle in 3.
- FFX's two scenes, at 80% to 91%, haven't been taken apart this way yet.
