# Letting the EE run ahead

A design for taking the domains out of lockstep, written before any code. The measurements
are from the benchmark scenes, with drawing on the GPU and the JIT on.

## The problem

The clock is conservative. The EE may run only as far as no other domain could still send it
anything: each follower's published time plus that follower's latency to the EE, which is the
lookahead, 8,192 cycles. So the EE can never be more than one lookahead ahead of the slowest
domain, whether or not that domain will ever send it anything.

A timeline of Katamari's tutorial (`PS2EMU_CLOCK_TRACE`) shows what that costs. Each domain takes
about 160,000 steps a second, of at most 2,048 cycles. The graphics domain falls behind in bursts
of VU1 work, the GS can't pass the graphics domain by more than the GIF's 64 cycles, and the EE
is held until the GS is within a lookahead. Every domain is busy about half the time, and the
EE's own work would run the scene at about 250% of real speed.

| In one second of Katamari | Host time |
|---|---|
| EE held behind the GS | 130 ms, 77,000 times |
| EE held behind the graphics domain | 114 ms, 8,300 times |
| EE reading the graphics domain | 69 ms, 2,100 reads |
| EE held behind the IOP | 26 ms, 28,000 times |

A longer lookahead isn't the answer: the lookahead is also the latency of every message to the
EE, and at 32,768 cycles disc boots reach different pictures.

## What actually reaches the EE

Everything that crosses from a follower to the EE's domain, by kind:

| From | What | How |
|---|---|---|
| IOP | SIF0 data | A stream of messages |
| Graphics | VIF1's interrupt, after a VIFcode with its I bit | A message |
| GS | The GS interrupt: SIGNAL, FINISH, LABEL and EDW (HSINT and VSINT come from the blanks on the EE's side) | A message |
| Graphics, GS, IOP | Registers the EE reads | The EE waits for the domain, synchronously |

Counted over a second of each scene:

| Scene | IOP to EE | Graphics to EE | GS to EE | EE reads of graphics | EE reads of the GS |
|---|---|---|---|---|---|
| Katamari's tutorial | 1,433 SIF0 quadwords | none | none | 2,095 | 181 |
| Disgaea's battle | 5,137 | none | none | 228 | 305 |
| Sonic | 8,243 | none | none | 732 | 366 |

And in all three, the GS's IMR is 0xFF00, which masks every GS interrupt. The GS can't send the
EE anything, and the graphics domain doesn't, yet they are what hold the EE back most.

## Two ways out

### Promises: a domain says when it could next speak

Each follower publishes, besides its time, the earliest time it could next send the EE a message.
Normally that's its time plus the lookahead, as now. But a domain that knows it can't send
anything for a while says so, and the EE may run to the earliest promise rather than the earliest
time plus the lookahead. Nothing is ever undone, so results are identical to today's, on any
number of threads, and snapshots stay exact.

- **The GS** sends only when an interrupt flag rises with IMR unmasking it. Only the EE writes
  IMR, through the GS's privileged registers. So the EE's side can keep the history of what it
  wrote, and the GS's promise is: never, while IMR masks every source from the GS's present time
  on; otherwise the GS's time, or the first moment after it that IMR unmasks a source, plus the
  lookahead. In all three scenes that's never, which takes away the largest hold.
- **The graphics domain** sends only after a VIFcode with its I bit. Whether one is coming depends
  on data the EE has sent and not yet seen processed, so a promise needs the VIF1 command stream
  skimmed for VIFcodes: their lengths follow from the codes themselves and the CYCLE register,
  which STCYCL in the same stream sets. A skimmer on the EE's side, as VIF1 data leaves its DMAC,
  would know whether any I bit is in flight; with none, the graphics domain's promise is never,
  until the EE sends one.
- **The IOP** keeps its latency. Its SIF0 data does reach the EE, its timing matters, as the disc
  boots showed, and it's rarely what holds the EE (26 ms a second, in short waits).

Reads still wait for the domain read, as now. Those are the 69 ms above in Katamari.

### Speculation: the EE runs ahead, and goes back when it was wrong

The EE runs past the safe point, with checkpoints, and if a message then arrives for a time it has
already passed, it restores the last checkpoint before that time and runs again with the message.
Followers process only the EE's messages up to the safe point, so a rollback never reaches them:
they chase the safe point while the EE works ahead. This covers every follower, including the
IOP, and needs no knowledge of what each could send.

It is much larger:

- **Checkpoints.** The EE's domain holds 32 MB of RAM, the scratchpad, VU0, the DMAC, the INTC,
  the timers, the IPU and the blanks, and its processes are fibers suspended mid-run, which
  `Machine::save_state` can only save when every process is parked. A checkpoint would need an
  undo log of RAM writes, kept by the JIT's store paths, and a way to save a fiber's stack.
- **The JIT.** Restoring RAM must drop compiled blocks from pages that change back.
- **Reads.** A read at a speculated time needs the domain read to stand there, which it can't
  until the safe point catches up, so reads still wait.
- **Rollbacks.** Every message from the IOP that lands in a speculated stretch costs a replay of
  that stretch: SIF0 traffic is 1,400 to 8,200 quadwords a second, in bursts, so a rollback for
  each burst.

## The plan

1. **The GS's promise.** Done, more simply than planned. The EE writes IMR synchronously, with
   the GS standing at the EE's exact time, so no history is needed: the GS tells the clock it's
   quiet whenever IMR masks everything, and the clock leaves a quiet follower out of the
   leader's bound. With the JIT, Katamari went from 154% of real speed to 177%, Disgaea's battle
   from 127% to 173%, and Sonic from 185% to 264%, with the same pictures. Now the EE spends,
   over two seconds of Katamari, 21% of its time held behind the graphics domain, 15% reading
   the GS, which keeps the graphics domain's pace, and 12% reading the graphics domain.
2. **The graphics domain's promise.** VIF1's interrupt is the only thing the graphics domain
   sends the EE. Unlike IMR, a VIFcode's I bit arrives as data, which VIF1 reaches later, so the
   promise needs counting on both sides:
   - On the EE's side, a skimmer reads VIF1's stream as it leaves, DMA and FIFO writes alike,
     knowing each VIFcode's length from the code and STCYCL, and notes the time of each one
     with its I bit set.
   - VIF1 counts the interrupts it has raised, and the graphics domain publishes the count with
     its time, after handing over the messages, so the EE never sees a count before the
     interrupts it covers.
   - The graphics domain's bound for the EE is then never when every I bit the EE has sent has
     been answered, and otherwise the later of its time and the oldest unanswered one's, plus
     the lookahead.
   - A VIF1 reset, written synchronously, clears both. Saved states would need the skimmer's
     state and its unanswered times, which changes the format, unless the skimmer can start
     over from VIF1's own state when a state loads.

   Built, and exact, but no faster, so left out (`experiments/patches/vif-expectations.patch`). A resync
   from VIF1's own state, what it holds and what the clock still holds for it, after every
   write to VIF1 and on loading a state, made the saved state's format unnecessary to change.
   The EE was no longer held by the graphics domain, but its waits moved into reads of
   VPU_STAT, which games poll until VU1 is done: in Katamari, holds went from 3.4 s to 0.9 s of
   the run, and read waits from 3.8 s to 6.5 s.
3. **Speculation** wouldn't help either: what's left is reads, and they wait under speculation
   too.

What holds the EE now is the guest's own serialisation, waiting for VU1, so the next gains are in
the graphics domain's speed: VU1, VIF1 and the GIF.

After each, the timeline says what holds the EE next, and the system checks and scenes must give
the same pictures, since nothing about the guest's timing changes.
