# The graphics domain's time

What holds Final Fantasy X and Shadow of the Colossus now, measured before deciding how to split
or speed up the graphics domain: VIF1, VU1 and the GIF, on one thread. With drawing on the GPU and
the JIT on, after the display stopped waiting for drawing.

## Where it goes

Each scheduler event timed with the cycle counter, over three guest seconds:

| Scene | Graphics thread busy | VU1's runs | The GIF's pumps | VIF1's pumps | The rest |
|---|---|---|---|---|---|
| FFX's campfire, 42% of real speed | 82% | 57% | 19% | 16% | 8% |
| SotC's opening, 20.5% | 79% | 65% | 13% | 14% | 8% |

The rest is the clock delivering what the EE sends, and the scheduler.

In SotC, VU1's compiled code itself is about 35% of the thread, so about half of VU1's time is
around it: calls out of compiled code, finding blocks, and XGKICK. Every upper instruction it uses
is compiled now. Its calls out, a guest second:

| Instruction | Calls |
|---|---|
| DIV | 4.4 million |
| FCAND | 4.3 million |
| WAITQ | 3.7 million |
| ILWR | 1.2 million |
| FCGET | 0.9 million |
| FCOR | 0.8 million |
| XTOP | 0.5 million |

They go through `run_lower()`, which decodes each one again and checks for every timed case,
then `execute_lower()`'s switch.

## Splitting the domain

The GIF is what could most easily move, to the GS's thread, which is idle four fifths of the
time. It would take at most 13% to 19% off the graphics thread, less the cost of sending PATH1's
and PATH2's quadwords instead of the GIF's writes. And PATH1 and PATH2 would lose the GIF's FIFO
as their limit: XGKICK and DIRECT stall on it now, and across domains the channel is a lookahead
deep, so VU1 and VIF1 would stop stalling where the PS2 does, which moves guest timing.

VIF1 and VU1 can't part: VIF1 writes VU1's memory while it runs, starts it, and waits for it.

*Decision.* Not worth it yet. VU1 is most of the thread, so it comes first.

## VU1

In order of what each is worth for what it costs:

1. **The timed lower instructions compiled, or called directly.** DIV, WAITQ and the flag tests
   as functions of their own, without `run_lower()`'s decoding; then WAITQ and the flag tests
   inline, since they only compare a cycle count or look through the flag history.
2. **Fewer runs.** VU1 runs about four million times a guest second in SotC, 128 pairs a burst,
   each finding its block in a hash map again.
3. **Flags only where they can be seen.** Each compiled arithmetic instruction works out MAC and
   the status flags, and each pair records them in the history, which tests read four cycles
   late. Within a block with no flag test, stall or end, flags that the next instruction
   overwrites can't be seen, except through the status flags' sticky bits, which must still be
   kept.

## What each would be worth, measured

Two of these can be bounded by experiment, with results that may be wrong, before writing any
of them properly:

- **Longer bursts:** VU1's burst at 512 pairs rather than 128 made no difference, SotC 20.5% to
  20.1% and FFX 42% to 43%. Its runs are short for other reasons: programs end, and XGKICK waits.
- **No flags at all** from compiled arithmetic, the most that eliminating dead flags could ever
  give: SotC 20.5% to 21.7%, FFX 42% to 44.8%. Six or seven percent, for a change that has to
  keep the sticky bits exact.
- **The timed calls** are about 7% of the graphics thread in SotC, of which calling them directly
  would save perhaps half.

*Conclusion.* No single change to the graphics domain is worth more than a fifth, and most are
worth a few percent. Its time is spread over VU1's compiled code, the calls around it, VIF1 and
the GIF, at about 3.5 host seconds a guest second in both scenes. Going much faster takes either
many of these together, or another thread's worth of work taken off it, of which the GIF is the
only part that comes away cleanly.

## What the bundle came to

- **The timed lower instructions:** WAITQ, WAITP and the divisions call functions of their own,
  decoded when compiled; the flag tests run inline, from the history entry four cycles back when
  it's there, which it is unless a stall has left a gap; ILWR and ISWR are compiled. FFX and SotC
  barely moved, 2% to 3% of the graphics thread, but Katamari went from 239% to 257%.
- **The GIF beside the GS** was tried and taken out. The scenes kept their frames and gained a
  few percent, but SotC fell from 21.5% to 17.5%, and its picture at 53 s changed. SotC unmasks a
  GS interrupt, so the EE runs no further than a lookahead past the GS's domain; with the GIF's
  work there, behind a stream from the graphics side, that domain trails further, the EE is held
  more, and the graphics side waits for the EE in turn. Moving work onto the GS's domain only
  pays where the GS is quiet.
- **Flags only where they can be seen** stayed undone here, as the sticky status bits need each
  instruction's flags anyway. It was done later, with VU1's programs compiled whole (2026-11-26,
  [vu-programs.md](../vu-programs.md)): each MAC ORed, the status made only where it's seen, and
  the history and the check for Q and P only where a test or a read follows. With XGKICK paced
  as the console paces it, that took SotC from 42% to 45% of real speed and FFX's ruins from 91%
  to 95%; [realtime.md](realtime.md), "Where it stands", has what's bounded since.
