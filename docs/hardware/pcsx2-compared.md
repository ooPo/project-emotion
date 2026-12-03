# A comparison, and what it says about this emulator

On 2026-12-02 the console's probe programs were run, unchanged, in another emulator, PCSX2
2.8.2, and its answers set beside the console's the way this emulator's are. The point is to
judge this emulator, not that one: a second implementation that was written by other people,
from other sources, is the only outside check this project's rules have had. Where it agrees
with the console and this emulator doesn't, there's something here to measure. Where it agrees
with the console and so does this emulator, the console's answer has been reached twice,
independently. Where the two emulators differ and this one matches the console, the rule rests
on this project's measurements alone, and wants the most care in how it's written up.

Nothing here is a score of PCSX2. It ran with its shipped defaults, which favour speed, in one
version, on one day, and nobody who works on it was asked. Its raw results are kept as
experiment data (`experiments/2026-12-02/pcsx2/results`), to find where to look, and aren't
tabled here.

## How

The suites are small programs that read commands from `host:` and write back what they saw.
The same ELFs the console ran were started in PCSX2 on a virtual display, with its own host
filesystem serving the commands, and its answer went through the probe script's own comparison
with the console's (`experiments/2026-12-02/pcsx2/run_suites.py`). A suite takes about two
seconds. The GS's suites ran in its software renderer, and the vector units' as they are.

## Where this emulator was behind

Each is a place where the other implementation gave the console's answer and this one didn't.

- **AA1's fringe.** On `antialiased` it had a third as many pixels wrong. Its edge code was
  read that day, which this project has since decided not to do again: the rule for which
  pixels make a triangle's fringe was taken from it, written here afresh, and then held to
  the console, where it bears out ([gs-hardware.md](gs-hardware.md#antialiasing) says so
  where it states the rule). `antialiased` went from 383 pixels wrong to 145, `antialiased-2`
  from 675 to 491, and a new suite of edges through pixel centres was added. The coverage's
  last step is still open.
- **A flag test after a long wait.** It was right where this emulator had been wrong until
  the day before ([discoveries.md](../discoveries.md)). That one was found and fixed here
  first, by a test; the comparison would have found it too.
- **EATANxy's and EATANxz's last bits,** on the one input `p-eatanxy` and `p-eatanxz` use:
  this emulator was 1 and 2 off in the last place. Found on 2026-12-02 by asking the console
  for more inputs: EATAN adds its constant before its last term
  ([vu-hardware.md](vu-hardware.md#the-efus-results)), and both suites match.
- **One pixel of `lines-2`,** on a diamond's edge. Found on 2026-12-03: which of a diamond's
  edges are outside goes by the line's longer axis ([gs-hardware.md](gs-hardware.md#lines)),
  and the suite matches.

## Where the console's answer was reached twice

On these, both emulators give the console's answer exactly, so neither the probe program nor
the read-back is an artefact of this project's own tools:

- **The GS:** which pixels a triangle, a sprite and a line cover; alpha blending in every
  mode; the alpha and depth tests; frame masks; every texture format; frames and Z buffers in
  each other's formats; fog's blend on flat colour, FOGCOL weighing 256 − F; and bilinear
  filtering's two cuts.
- **The vector units:** Q's latencies, P's for most of the EFU, the random numbers, and the
  flags' four-cycle delay, counted in cycles, the case after a wait included.

Two rows of [what was looked for elsewhere](README.md#what-was-looked-for-elsewhere) had
bilinear's rounding as unread and fog's weight as unsettled; both are in this list.

## Where this project's rules stand alone

The two emulators differ on these, and this one matches the console. That makes them the
rules with no second implementation behind them, checked only by this project's suites on
one console:

- 1/Q from a table of 128 lines, with S, T and Q on one exponent.
- The level of detail from a table, worked out once for 4 pixels by 2.
- Gouraud colour in blocks, and depth in groups through the setup reciprocal.
- A sprite's texels stepping from its first vertex and landing short of a boundary.
- Textures under 8 texels filtering past their edge.
- A PSMCT16 frame folding a 24- or 32-bit Z buffer, in part.
- The stalls of data hazards as time, XGKICK reading its packet as it goes, and integer loads
  with several fields.

They're the ones a second console, or a second pair of eyes on the probes, would do most for.

## What it couldn't say

- **The IPU.** Its 29 suites ran and can't be compared this way: the probe's way of taking
  the IPU's output reads back zeros there, so nothing is known about decoding from it. The
  probe wants looking at first.
- **The EE's timing and FPU suites** print their answers and keep no file, and the IOP's need
  a pad, a card and a disc in the machine; neither was tried.
- **A hardware renderer.** The GS's suites were also run in its Vulkan renderer, which isn't
  meant to be exact; nothing is drawn from that.
