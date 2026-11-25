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
