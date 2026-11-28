# The GS, as a notebook

This was `docs/hardware/gs-hardware.md` until 2026-11-28: the GS's rules together with how each
was found, what was tried first, and what each did to the suites' scores, as it grew over three
weeks of measuring. The rules as they stand are now in
[hardware/gs-hardware.md](../hardware/gs-hardware.md), stated once each; this is kept for the
reasons, the dead ends and the dates, and isn't brought up to date.

What a PlayStation 2's Graphics Synthesizer does, measured by drawing primitives on a console and
reading VRAM back: which pixels a primitive covers, and what values it gives them, where the GS
User's Manual stops; and what the BIOS and games showed about its memory, registers and display.
It's written for anyone writing homebrew or an emulator who needs to know what the GS really
does, and it's the one place this project keeps what it knows about the GS:
[discoveries.md](../discoveries.md) only tells the story of the surprises, and links here. How
packets reach the GS, through the GIF and its paths, is in
[vif-hardware.md](../hardware/vif-hardware.md#the-gif).

Each fact says how it's known:

- **Measured:** on a console, by `scripts/gs-probe` or `scripts/gs-frame`. Everything under
  [Findings](#findings) is measured unless it says otherwise.
- **Manual:** stated in the GS User's Manual.
- **Observed:** in what the BIOS, gsKit's samples or games do on the emulator.
- **Recalled:** from PCSX2, as remembered, and good enough so far.

Both of the emulator's renderers, the software one and the GPU's, draw by the rules measured
here, and agree with each other in every pixel; where they still differ from the console, the
section says so.

Everything here was measured on one console, a SCPH-30001 ([which one, exactly](../hardware/README.md#the-console)), a networked PS2 running ps2link, unless it says
otherwise. The data is in `tests/hardware/results`, and `scripts/gs-probe` repeats every
measurement.

## How it's measured

1. **Commands.** `scripts/gs-probe` writes a list of GS register writes and VRAM reads to a
   file, `probe.cmd`. A suite clears a 512x256 PSMCT32 frame at the start of VRAM, then draws one
   primitive into each of 128 cells of 32x32 pixels, each with its own scissor, so the primitives
   can't touch each other. Every register a draw depends on is set first; nothing is left as the
   BIOS or a previous program had it.
2. **The console.** `tests/hardware/gs_probe.c` runs on the PS2. It reads `host:probe.cmd`,
   sends the register writes through PATH3 as A+D, reads VRAM back where asked, and writes what
   it read to `host:probe.out`. It shows the frame on screen while it works.
3. **The emulator.** `gs-replay` runs the same commands through the emulator's GS and writes its
   reads in the same form, so the two compare byte for byte.

The file holds 64-bit little-endian words: the magic `GSPROBE1`, then commands, each a kind and
its operands, ending with kind 0.

| Kind | Operands | Does |
|---|---|---|
| 1 | register, value | Writes a GS register |
| 2 | BITBLTBUF, TRXPOS, TRXREG, quadwords | Reads that many quadwords of VRAM back to the host |

### Reading VRAM back

The GS User's Manual describes transfers from local memory to the host only in outline. This
sequence works, and returned an uploaded 64x32 image unchanged:

1. Clear CSR.FINISH by writing 1 to it.
2. Through PATH3, write BITBLTBUF (source base, width and format), TRXPOS, TRXREG, FINISH, and
   TRXDIR = 1, and wait for the GIF's DMA to end.
3. Wait for CSR.FINISH, which says everything drawn before has landed.
4. Turn the bus around: set VIF1_STAT.FDR (bit 23 of `0x10003C00`), then BUSDIR (`0x12001040`)
   to 1.
5. Start DMA channel 1 (VIF1) toward memory: MADR to the buffer's physical address, QWC to the
   size in quadwords, then CHCR to `0x100`, which is normal mode, from the peripheral, started.
   Wait for CHCR's start bit to clear.
6. Put the bus back: VIF1_STAT to 0, BUSDIR to 0, and clear CSR.FINISH.
7. Invalidate the data cache over the buffer before reading it.

Writing image data to HWREG through A+D, one doubleword at a time, uploads as IMAGE mode does.

A read has to fit one DMA: QWC is 16 bits, so at most 65,535 quadwords, and a larger area goes
in strips of rows, each with its own TRXPOS. Asked for more, the channel moves nothing, and the
GS, still part-way through the transfer, never signals FINISH for the next one.

Neither a transfer of zero width or height (start-up code writes zero to every register, TRXDIR
included) nor HWREG writes past the end of an upload leave the GS waiting; a 256x256 PSMCT24
upload finished with its 24,576 doublewords and with 32,768.

### Talking to ps2link

ps2link takes commands, and sends console output, as UDP on port `0x4712`, and serves `host:`
files over a TCP connection the host makes to port `0x4711`. Each message starts with a
big-endian command word and a 16-bit length. The console output comes from a different source
port than the one commands go to, and a ps2client that waits for an answer from the port it sent
to concludes that ps2link "accepted the connection but does not answer". `scripts/ps2link`
speaks the protocol directly, and serves `host:` from a folder. A reset command
(`0xBABE0201`) first ends a probe still running from before.

## Memory, registers and display

- **The manual's pixel storage tables are the specification.** *Manual.* Chapter 8's block,
  column and word tables translate almost directly into code. The same few tables cover all 13
  formats, once you see that the 8-bit and 4-bit formats alternate a rotated word table by row
  and column. The Z formats differ only by XORing the block number with 24.
- **In interlaced FRAME mode, each line of a buffer fills two lines of the picture.** *Observed.*
  The BIOS's first-run screen, read as 448 lines of one buffer, ran on into the next page and
  showed the other buffer below it.
- **A frame's length in lines is the sum of SYNCV's six fields:** 525 for NTSC, 750 for 720p
  and 1125 for 1080i. *Observed, recalled:* the fields' layout is PCSX2's as remembered, and the
  totals are the evidence for it. gsKit's `hires` waits for line 405 of a field, which a fixed
  NTSC timing never reaches. Separating 240p from 480p by SMODE1's divider, and PAL's 625 lines,
  are untested.
- **The picture starts at DISPLAY's DY,** not straight after blanking. *Observed:* gsKit's `hires`
  counts h-syncs from v-sync to redraw slices of the buffer while it's scanned out, so a picture
  started a few lines late leaves a corrupt row above each slice's boundary. Since no single
  moment of VRAM holds such a picture, the emulator builds each frame line by line as the beam
  passes.
- **The GS's interrupt is a level, `CSR & ~IMR`, not an edge.** *Observed.* gsKit's `hires` and
  `coverflow` unmask HSINT long after it's set and wait; an interrupt raised only when a flag is
  newly set never comes.
- **GS registers answer byte reads away from their base.** *Observed:* gsKit reads CSR's field
  flag with `lbu` at `0x12001001`.
- **With LCM 0, the level of detail comes from Q even for UV coordinates.** *Manual.* A program
  that leaves Q at 0 selects the minification filter as soon as it has mipmaps.

## Findings

### Which pixels a triangle covers

The coverage rule below matched the hardware in every pixel of 128 random flat triangles (8,326
pixels), a third with vertices on whole pixels and a third on half pixels, and of 128 Gouraud
triangles, 32 long ramps, and 128 triangles drawn into the Z buffer.

- Vertices are in 12.4 fixed point, after XYOFFSET is taken away.
- Pixel (x, y) is sampled at exactly (x, y): the whole-number coordinates, not half a pixel
  further on.
- A pixel is covered when its sample point is inside all three edges. A sample exactly on an
  edge counts only for a top edge, horizontal with the inside below it, or a left edge, with the
  inside to its right: the top-left rule.
- The edge test is exact: the edge function `(x1 - x0)(y - y0) - (y1 - y0)(x - x0)` in whole
  sixteenths, with no rounding.
- The scissor then keeps pixels inside its rectangle, both ends included.

### Which pixels a sprite covers

Matched in every pixel of 128 random sprites (15,306 pixels), on whole, half and any sixteenth
of a pixel. A sprite covers the pixels whose sample points are inside its rectangle, including
its left and top edges and excluding its right and bottom ones: from `ceil(x0)` up to but not
including `ceil(x1)`, and the same down. Either corner may come first.

### Gouraud colour

The hardware doesn't give the value of the exact plane through the three vertices' colours,
rounded down. Across 128 random triangles, 19% of channel values differ from that by one, and
nine of 36,164 by two. What it does is still being worked out, but its shape is clear.

**It works in blocks of 8 pixels, lined up with the screen.** Ramps whose colour changes only
from left to right, by exactly 1, 2 or 1/2 a step a pixel, show it. Below, each character is a
pixel of a row, `.` where the hardware gives the exact value rounded down, `-` where it gives
one less and `+` one more, and the rows are lined up so that each 8 characters are a block at a
multiple of 8 on screen:

```text
slope +1/2, from x 0.875   ..-.-.-...-.-.-...-.-.-...-.-.-...-.-.-...-.-.-.-.-.-.-.-.-
slope -1/2, from x 0.875   ..+.+.+...+.+.+...+.+.+...+.+.+...+.+.+...+.+.+.+.+.+.+.+.+
slope +1,   from x 16.75   .....--......--.....---....----...-----...-----..------.---
slope -1,   from x 16.8125 ....+++.....+++....++++...+++++..++++++..++++++.++++++++++
slope +1,   from x 16      ..------..------.------------------------------------------
```

- Within a block, the errors fall where the exact value is a whole number, and they grow along
  the block. The GS steps from pixel to pixel by a gradient slightly smaller than the exact one,
  toward zero, so a rising ramp falls just short of each whole number and a falling one stays
  just above.
- Each block starts again from a more accurate value, so its first pixel is almost always
  right. Its start drifts too, more slowly, so more pixels of each block go wrong further along.
- Rising and falling ramps of the same size mirror each other exactly.

**It doesn't depend on the vertices' order,** or where the triangle is. The same triangle sent
in all six orders gave the same pixels, in 16 triangles of 16, and so did 32 copies moved by
multiples of 32 pixels.

**What doesn't explain it:** a gradient in fixed point with 4 to 16 fractional bits, rounded
down, toward zero or to nearest, stepped from any vertex or the top one, with or without its
products rounded, matches 90% of values at best; nor does a truncated reciprocal of the
triangle's area, as sprites use, on its own.

**The rule, for triangles that vary one way.** Ramps so shallow that each step is many pixels
long show where the GS's value crosses a whole number to within a fraction of a pixel, and so
measure it far more finely than steep ones. Suites of them (`shallow-ramps`, `vertical-ramps`,
`slanted-ramps` and others in `scripts/gs-probe`) give this, which matches every value of every
ramp suite but a handful in ten thousand (`scripts/gs-interpolation` scores it):

- **Blocks of 4 by 2 on a textured or fogged triangle** (2026-11-28). Everything below is as
  measured on plain triangles, in blocks of 8. With TME or FGE set the blocks are 4 wide,
  anchored at their third pixel all the same, which is the GS drawing 8 textured pixels a cycle
  where it draws 16 plain ones. It was found from fog: the same Gouraud triangles drawn with
  fog off, and with fog of 255 at every corner toward white, which leaves a whole colour as it
  is, differ in 5% of pixels, all in the second half of a block of 8
  (`experiments/models/fog-ramps.py`, `fog-blocks.py`). Blocks of 4 fit 99.93% of those
  triangles, of the ones with fog alone varying, and of the same ones modulated by a flat
  texture, where blocks of 8 fit 94%. Fog itself steps by the same rule as a fifth channel.
  `fog` went from 1,016 pixels differing to 12, `texture-functions` from 439 to 2 and
  `game-primitives-2` from 450 to 35. Not measured: lines.
- **Blocks of 8 by 2.** Rows go in pairs, from an even row. Along every pair, blocks start at
  the same place, set by the leftmost vertex's x: the first column of pixels right of it, down
  to an even one, or the vertex's own column when it's on one and the triangle covers a pixel
  of it, as it does with an upright left edge down from there or a flat top starting there
  ("Where blocks start", below). Not at multiples of 8 on screen, which only looked so because
  the first ramps all started near x = 16; and not at each pair's own first pixel, which ramps
  with a left edge sloping down to the right can't tell apart, since their rows move 8 pixels a
  pair.
- **Gradients through an 8-bit reciprocal.** The change per pixel is the exact one times a
  reciprocal of the doubled area, `(x1 - x0)(y2 - y0) - (x2 - x0)(y1 - y0)` in sixteenths, with
  8 significant bits, truncated: so it falls short by up to 1/128 of itself. This fits every one
  of 352 ramps; 7 or 9 bits don't.
- **Two precisions.** Between blocks, values step by that gradient cut toward zero to 10 bits
  below the point, 8 of it along a pair and 2 down. Inside a block, pixels step by it cut to 4
  bits: so a gradient of 1/32 a pixel doesn't change inside a block at all, and one of 1 a pixel
  falls 1/16 short each pixel.
- **An anchor 2 pixels in.** Each block's value is anchored at its third pixel, worked out from
  the leftmost vertex with the 10-bit gradients; the pixels before and after it step back and on
  from there. The anchor is on the pair's top row when the leftmost vertex is the top one, and
  on its bottom row otherwise, the top row then stepping back up from it by the 4-bit gradient.
- **Mirrored when the middle vertex is on the left.** All of the above is for a triangle whose
  middle vertex, by height, is right of the long edge from its top vertex to its bottom one. One
  whose middle vertex is on the left comes out as its mirror image would: as if pixel x were
  1 - x, the blocks laid out, rounded and anchored from the right. So the GS seems to work
  across such a triangle from its long edge, whichever side that's on. A triangle with a flat
  top or a flat bottom isn't mirrored, though a flat bottom's left vertex sorts as the middle
  one and sits left of the long edge (`bottom-left-ramps-down`, below).

How these were found: ramps whose values change only along a row, in shapes with the left edge
sloping down to the left (`left-slanted-ramps`, `low-right-ramps`) or bending at a middle vertex
(`bent-left-ramps`), each in variants with three times the gradient or twice the slope, showed
an anchor off from the exact value by a constant per triangle. The constant was the distance
from the top vertex to the leftmost one times the gradient's shortfall, 1/1024 a pixel at both
gradients, which looked independent of the gradient; and for the bent shapes, half a step more
in the gradient's direction, which is what working from the other side gives.

**Where blocks start, mirrored** (`bottom-left-ramps`, 2026-11-14: tall triangles whose leftmost
vertex is the bottom one, value along x only). A mirrored triangle's blocks start at the next
whole pixel above its mirrored top vertex even when that's already whole, before going down to
an even one; an unmirrored one's at the whole pixel itself. In the triangle's own pixels both are
the same rounding seen from either side. It only shows with a top vertex on a whole pixel, as
in this suite's first band, the menus and PS2SDK's samples, whose blocks had sat 2 pixels off:
every pixel of `bottom-left-ramps`, `bent-left-ramps` and `bent-left-ramps-far` matches now, the
other bent ramps nearly so, and random triangles' colour misses 1,257 pixels rather than 1,299
and depth 139 rather than 152. Depth's twin, `z-bottom-left-ramps`, still misses in two of its
eight bands, where the console's reciprocal doesn't fall short ("Depth", below).

**Flat-bottomed triangles aren't mirrored** (`bottom-left-ramps-down`, 2026-11-14: rising 1/32
a pixel along x and k/32 a row, k 1 to 8 by band, the two bottom vertices on one row). These
looked badly wrong at first: the rule got 66.7% of colour, the exact plane 85.8%, and in half the
bands the console sat exactly half a step below the rule. But `bottom-left-ramps`, which matches,
has its bottom-right vertex half a pixel lower, and this suite's share a row: sorting by height
then x makes the bottom-left vertex the middle one, left of the long edge, so the rule mirrored
them. The console doesn't. Unmirrored, every band matches 98–100%, colour and depth
(`z-bottom-left-ramps-down`); mirroring flat-topped triangles instead, as sorting ties from the
right would, breaks every flat-topped ramp suite. Random triangles' colour went from 95.5% to
96.6% in `scripts/gs-interpolation`, and `gs-probe`'s from 1,257 values differing to 996, with
fog, dithering and the 24-bit frame suites gaining too. The same shapes with values changing only
down the screen (`bottom-left-ramps-vertical`) matched throughout, as their x gradient is zero.

**Where blocks start is the leftmost vertex's doing, not the top one's** (2026-11-28). The rule
had the blocks start from the top vertex's x, and random triangles matched 96.6%: those whose
leftmost vertex is the top one 99% and more, those whose leftmost is the bottom one 92%. Every
ramp suite agreed with the top vertex because their left edges all move by a multiple of 8
pixels from top to bottom, so either vertex gives the same blocks. Taking one failing triangle
and drawing it with planes that change one way only settled which half was wrong: every plane
changing down the screen came out exact, and one changing a level a pixel across had 84 of its
250 values wrong, the console's blocks sitting 2 pixels left of the rule's. Then 64 triangles
whose long left edge leans left by 0 to 31 pixels in 24 rows, coloured by x exactly, each fitted
for the block start that suits it (`experiments/models/gouraud-grid.py`): the start never moves
with the top vertex, and is the leftmost vertex's column, the one after it when that vertex is
a bottom one on a whole pixel. The last cases were top vertices on whole pixels: their own
column when the triangle covers a pixel of it, the next when it doesn't.

With that, random triangles' colour matches 99.93% (`gouraud-triangles` misses 24 values where it
missed 996), `invariance` every value where it missed 1,048, and the suites that draw Gouraud
triangles among other things gained as much: `context-2` 1,048 to 17, `frame-24` 995 to 46,
`primitive-kinds` 630 to 15, `dithering` 110 to 3. Depth, which starts its own steps at the same
place, gained too (`z-gouraud-triangles` 140 to 75, `z-invariance` 208 to 128).

**In the renderers.** `GsShading` in `src/gs/interpolation.h` does all of this in integers, and
both the software renderer and the GPU's shader shade Gouraud colour with it: `gs-probe`'s
random Gouraud triangles went from 4,775 values differing from the console to 1,299, dithering
from 604 to 113, and every ramp suite to none or a few. Z, fog and texture coordinates still vary
by the exact plane.

**Fog steps the same way.** Interpolating fog by the same rule, with the fog blend measured
before, gets 94.1% of the fog suite's values, against 91.6% with fog by the exact plane (and
colour by the rule either way), so both renderers shade fog with `GsShading` too: the suite went
from 1,699 values differing from the console to 1,237, much of the rest colour's own.

**Not yet everything.** Random triangles match 95% of values (the exact plane 81%). The misses are
no longer whole triangles off by one, but scattered ones in some triangles, both up and down.
What's known of them: they don't come from the steps inside a block, since cutting those to 5,
6, 8 or 10 bits instead of 4 does worse everywhere, nor from clamping. They're three times as
common in blocks left of the grid's start, in rows that reach out past the top vertex, as in the
blocks right of it. In a triangle, the shift each pair of rows needs is the same for both of its
rows but changes from pair to pair, falling a little each pair and jumping up by about 1/16 now
and then: as if each pair's start were stepped down the left edge with rounding of its own, not
worked out afresh from a vertex. Ramps with slanting edges and values that change down the
screen too (`slanted-ramps-down`, `bent-left-ramps-down`, `low-right-ramps-down`) reproduce it:
the rule gets 95% of them. Their shape is the same as `left-slanted-ramps`, where the anchor is
where the leftmost vertex puts it, 0.064 below the exact value, in every pair of rows; with
values rising 1/16 a row as well, it's within about 0.01 of the exact value instead, falling by
0.002 a pair. No vertex, nor any mix of one vertex's x and another's y, accounts for both, so
the anchor's reference depends on the gradients, not only the shape.

Varying the vertical gradient in that shape (`slanted-ramps-down-2`, `-4`, `-8`, `slanted-ramps-up-1`,
`-4`), and the left edge's slope from 1 to 8 pixels a row with values rising, flat or falling
down the screen (`edge-slope-ramps`, `-down`, `-up`), separated two things. With no vertical
change, the anchor is exactly where the leftmost vertex puts it, at every slope. With one, it's
the gap between the vertical gradient and its 4-bit cut higher or lower, whatever the gradient's
size: which is where anchoring on the pair's bottom row puts it. Every one of those suites
matches 99.6% or more that way.

Random triangles then matched only 95–96%: those whose leftmost vertex is the top one 99–100%,
those whose leftmost vertex is the bottom one 92–98%. It wasn't the anchor: the blocks themselves
started in the wrong place for those ("Where blocks start is the leftmost vertex's doing",
above), and with that put right 99.93% match.

### Depth

Z is nearly exact, at any size. Across 128 random triangles into a PSMZ32 buffer, with ranges
from 4 to 32 bits, and 32 long ramps across the whole of Z32, it's the exact plane rounded down
in 90% of pixels, and otherwise one more or one less, never further.

- **The error is small and absolute.** It's off by one only where the exact value is within
  about 0.15 of a whole number, whether Z is near 2 or near 4 billion. So Z isn't a float: its
  error doesn't grow with its size.
- **It isn't a straight line along a row, and it doesn't restart in blocks.** On a ramp whose
  depth changes only from left to right, every row of a triangle has the same errors, so they
  depend only on x. But in most ramps no straight line fits the error, while short runs of
  pixels fit one equally well wherever they start: there's no 4, 8, 16, 32 or 64 pixel block
  that the GS starts again from.
- **It isn't a fixed-point gradient** stepped from a vertex, with 8 to 24 fractional bits,
  rounded down or toward zero.

**Measured like colour.** Each colour suite also runs as a depth suite (`z-unit-ramps` and the
others in `scripts/gs-probe`): the same triangles, each vertex's red as its Z, written to a
Z buffer and read back, so depth's stepping can be read at the same small values colour's was.
What they show so far:

- **Not colour's reciprocal.** Depth stays within a fraction of a step of the exact value along
  a 255-pixel ramp, where colour's 8-bit reciprocal would drift by more than a whole step, so
  depth's gradients come through a far more precise one: 15 significant bits or more fit as well
  as the exact quotient.
- **Pairs of pixels, not colour's blocks.** On the shallow ramp, depth changes only at even
  pixels, and every crossing fits a value worked out at each even pixel, stepped from pair to
  pair by the gradient cut to 10 bits: the same 31/1024 a pixel colour steps blocks by, since a
  gradient just under 1/32 cuts to that whatever its precision. The odd pixel of a pair steps
  from the even one by the gradient cut to 4 or 5 bits; rows go in pairs as for colour.
- **How close.** That fits the shallow ramps to 99.9%, the steep ones to 96.5%, random
  triangles to 97.8% and the invariance suite to 98.6%, where the exact plane gets 82%, 84%,
  96.7% and 97.0%. What's left repeats every 4 pixels on ramps of half a step a pixel, as if
  pairs were themselves grouped. Ramps of exactly half a step a pixel, each band starting 9/16 of
  a pixel further on (`half-ramps` and `z-half-ramps`), show it: the colour rule matches the
  colour version in every one of 128 bands, but depth misses only where the exact value is
  nearly whole, and there in the second pair of every 4 pixels from the block start, before
  spreading to every pair further along. Groups of 4 or 8 with their own steps for the second
  pair and the odd pixel, at 4 to 8 bits, reach 98.4% of those at best and hardly change the
  rest. The renderers keep the exact plane for depth until it's closer.

**The rule, 2026-11-14.** Held as code in `scripts/gs-depth`, so that each guess is scored
against every depth suite, the misses on half-step ramps showed where they were: only in the
first pair's odd pixel of every 4, always one high. Bounding each pixel's step from the answers
found the rest:

- **Gradients through a reciprocal that usually falls a little short,** which is what makes a
  gradient of 1/32 a pixel step by 31/1024. It was taken for 40 significant bits, truncated,
  until 2026-11-28; "The gradients" below has what it is.
- **Groups of 4, anchored at their third pixel.** From colour's start, every 4 pixels make a
  group, whose third pixel is on a chain worked out from the leftmost vertex with the gradients
  cut toward zero to 10 bits, as colour's anchors are.
- **Steps out from the anchor, each cut to 4 bits and rounded away from it.** The fourth pixel
  steps on by the gradient cut down; the second steps back by it cut up; the first steps back by
  twice the gradient cut up, not by two steps.
- **The gradient those steps start from is cut toward zero to 6 bits first** (2026-11-28). So a
  gradient 1/64 to 3/64 past a sixteenth steps back by the sixteenth below, not the one above,
  and twice it rounds up only from a half. The z- suites' small gradients rarely showed it; ramps
  256 pixels long over an area that's a power of two, where the reciprocal is exact and the
  chain's step is whole, bound each step to a few hundredths (`experiments/models/depth_steps.py`),
  and every one of 256 such ramps then fits to the pixel. It took `z-invariance` to a full match,
  `z-gouraud-triangles` from 75 pixels to 7, `z-ramps` from 264 to 35 and `depth` from 171 to
  100.
- **Rows and mirroring as colour's:** rows in pairs, the other row stepping by the vertical
  gradient cut toward zero to 4 bits, and a triangle whose middle vertex is left of its long edge
  worked out as its mirror image.

It matches every pixel of 9 of the 14 depth suites and 99% or more of 4 others, 98.3% of random
triangles where the exact plane gets 96.7%, and across the whole of Z32 halves the exact plane's
misses (`depth` 333 to 212, `depth-ramps` 3,776 to 1,952). Both renderers use it
(`GsShading::Depth`). What's left is the same kind of triangle colour's rule misses, mostly
those whose leftmost vertex isn't the top one.

**The gradients, solved 2026-11-28.** What the rule above calls "a reciprocal with 40
significant bits, truncated" is this, which fits every one of 1,365 ramps asked of the console
for it, `z-bottom-left-ramps`, `z-reciprocal-sweep` and `-2` to the pixel, and all but a ramp or
two of the suites kept to hold it (`z-step-ramps`, `z-two-edge-ramps` and their seconds):

- **Differences in Z are taken from the triangle's third vertex,** the one that sets it
  drawing. Each combines with the other vertex's edge as usual: across, dp · yq − dq · yp over
  the doubled area, the y's being the edges' heights from that vertex. A difference's sign is
  kept apart from its size: halves are of sizes, and every cut is toward zero.
- **Both differences under 2^16 in size: one product.** Their combination goes through the reciprocal
  of the doubled area that texture coordinates use ("Texture coordinates on sprites" below: a
  tangent line from the centre of the area's bucket), and is cut toward zero to 10 bits. That's
  the chain's step.
- **Either difference 2^16 or more: two products.** The upper halves of the differences' sizes
  combine with the edges, and the lower halves separately; each combination is multiplied by a reciprocal
  of the area of 32 significant bits, rounded, and cut toward zero to 10 bits, and the step is
  the two cut products added. So it can be one less than the exact gradient cut once, and, where
  the two combinations have opposite signs, one more.
- **The reciprocal's table.** The tangent line starts from an entry for the bucket's centre,
  1/c to 32 significant bits, and for 99 of the 256 centres the entry is just under 1/c, for
  the rest at or over it. An area that is its bucket's centre (one whose odd part has exactly 10
  significant bits) therefore keeps a gradient that comes out whole only if its entry isn't
  under; any other area loses a parabola's worth and never does. `entries_under` in
  `src/gs/interpolation.cpp` holds the 256 answers.

**How it came apart.** For two weeks the suites showed a gradient of exactly 1/32 a pixel
stepping by 32/1024 for some areas and 31/1024 for others, by "about the 32nd bit" of the
reciprocal but by no rounding, and the long ramps across all of Z32 falling short by 0, 1 or 2
of the step's last place whatever width the reciprocal was given. Each part needed its own
question:

- *Which areas* (`depth-reciprocal.py`, `depth-ten-bit.py`): 6,144 small triangles with Z of
  exactly 16 a pixel showed only areas with exactly 10 significant bits ever keeping the full
  gradient, and all 256 of those asked one by one answered the same whatever the triangle's
  shape.
- *The step itself* (`depth_steps.py`): a ramp 256 pixels wide over a power-of-two area has an
  exact reciprocal and a whole step, so every pixel's rounding bounds the steps inside a group
  to a few hundredths; and over other areas the chain's step can be read to its last place.
- *Halves* (`depth-halves.py`): with one shape and many Z differences the step was the exact
  one cut when the difference was under 2^16 or a multiple of it, and otherwise that or one
  less: two cuts. The lower half alone was short by a part in 2^20, the upper over by a part
  in 2^32.
- *Area by area* (`depth-multiplier-sweep.py`): across 32 consecutive widths the lower half's
  shortfall followed the tangent line's parabola, measured on sprites the same day, and the
  upper's stayed within a part in 2^32 either way: 1/area rounded at 32 significant bits in 29
  of 32, the others rounding the other way from within a tenth of a half.
- *The lower half beside an upper* turned out to go through the upper's reciprocal, not its
  own: with that, all 1,019 single-edge ramps fit, at three heights and four widths.
- *Two edges* (`depth-two-edges.py`, `depth-products.py`): triangles with a Z difference on
  each edge fit differences taken from the first vertex in all but one kind, where they fit
  those from the last, and the halves combine with the edges before they're multiplied, not
  after. Both kinds' vertices had the least Z, which was taken for the rule, and wasn't: the
  probes kept as suites drew kinds the first ones hadn't, a large difference beside a small one
  of the same sign, and a quarter of them missed. Every choice of vertex scored against the
  suites gave the third, 246 ramps of 252 against 196, and gs-probe's random triangles agreed
  (`depth` 31 pixels to 15).

`depth-ramps` went from 1,938 pixels differing to 142 and `depth` from 100 to 15; with the
table, the three sweep suites from 7,016 to none.

**Not known yet:** the upper reciprocal's rounding where it lands within a tenth of a half,
which is what `depth-ramps` still shows; and whether colour's 8-bit reciprocal is this table's
entry cut short.

**With the depth test off, nothing writes Z** (`depth-tests`). TEST's ZTE of 0 passes every
pixel, whatever ZTST says, NEVER included, but no pixel writes the Z buffer, even with ZBUF's
mask clear. Every depth test, on and off, with Z writes masked and not, over a random Z buffer,
matched in every pixel once the emulator stopped writing Z with ZTE off. Final Fantasy X draws
millions of primitives so.

**With the frame in a Z format, the Z buffer is laid out as a colour buffer** (`z-formats`). A
Z format's blocks are its colour twin's, renumbered (block XOR 24), and moving pixels between
them through transfers bears that out. But with FRAME's own format a Z one, PSMZ24 say, the GS
writes Z to the Z buffer through the colour layout, not the Z one: the Z for pixel (0, 0) lands
where PSMCT32's pixel (0, 0) is. So the Z buffer is always laid out the other way from the frame.
Gran Turismo 4 draws into PSMZ24 frames.

### Texture coordinates on sprites

Solved, 2026-11-28: every pixel of the four sprite suites, small and large, nearest and bilinear,
and of 1,300 sprites asked of the console one question at a time.

- U and V step from the sprite's **first vertex**, the one sent first, not the top-left one.
- **A gradient, then steps.** The gradient for each sixteenth of a pixel is the change in U, in
  sixteenths of a texel, times a reciprocal of the width in sixteenths of a pixel, **cut toward
  zero to 15 bits below the point** (11 for a whole pixel, as on triangles). A pixel's U is the
  first vertex's plus that gradient times its distance, rounded down, and the texel is that
  rounded down. V and the height go the same way.
- **The reciprocal is interpolated, in a straight line, from the centre of a bucket.** Take the
  width's top 9 bits and replace everything below them with a half: that's the centre c, 4104
  for any width from 4096 to 4111, and w + 1/2 for a width of 9 bits itself. The reciprocal is
  1/c - (w - c)/c^2, the tangent to 1/w at c, so it falls short of 1/w by (w - c)^2/c^3:
  nothing at the centre, and most at a bucket's two ends, a part in 2^18 at worst. **A power
  of two's reciprocal is exact.**

So the gradient is a hair smaller than the exact one unless the width is a power of two or a
bucket's centre, and a coordinate that would land exactly on a texel boundary lands just short of
it, toward the first vertex; across hundreds of pixels it's a sixteenth of a texel or two short.

**How it was found.** The first rule, one product through a reciprocal truncated at 28 bits,
fitted every small sprite and left 70 pixels of `large-sprites` and 1,922 of
`large-bilinear-sprites`. Their misses lay just short of a texel boundary hundreds of pixels
along, by more than any reciprocal of that precision loses: a gradient cut to 15 bits fitted
both nearest suites, and left 431 bilinear pixels. Then the console was asked directly
(`experiments/models/sprite_steps.py`): sprites two rows tall and up to 500 pixels wide over the
checker texture with bilinear filtering, where red is the weight of the texel to the right, so U
shows to a sixteenth of a texel at every pixel and the gradient can be bounded to a few
hundredths of its last place. On random sprites the gradient was the exact one cut to 15 bits in
124 of 128, and one lower in the 4 whose exact gradient was only just above a whole number: a
reciprocal a little short. Sprites built to sit just above a whole number, 32 to a width, then
bracket how short for each width (`sprite-reciprocal-by-width.py`): nothing at 5000, 7000 and
4104, 3 or 4 parts in 2^32 at 4097 and 4112. Sweeping consecutive widths drew it: a parabola
that repeats every 16 from 4096, every 8 from 2048 and every 4 from 1024, zero in the middle of
each. That's the error of a tangent line. Widths of 9 bits and fewer showed the centre is a half
above them, and 1024 that a power of two is exact.

**S and T on sprites** step the same way, measured with the same sprites given S and T as
floats with Q of 1 (`experiments/models/sprite-st.py`, `sprite-st-floats.py`, 2026-11-28):

- **Each value is cut to 15 bits** from the first bit of the largest value it's held with
  ("S, T and Q" below says which those are). Sprites whose S values were any floats came back
  as if their S had been truncated so, 256 of 256, where the whole float fits 3.
- **The same gradient through the same reciprocal,** cut toward zero at a place that depends on
  that largest value: for a whole pixel, down to half the last bit of its 24-bit float, and for
  a sixteenth of a pixel four places more. So where U's gradient always has 15 bits below the
  point in sixteenths of a texel, S's has 15 when the larger S is 8 to 16 texture widths, 16
  when it's 4 to 8, and so on.

All 768 sprites asked fit; dividing exactly, as the emulator did, fitted one in five.

**In the renderers:** `sprite_along()`, `sprite_st_along()` and `through_reciprocal()` in
`src/gs/interpolation.cpp`; the GPU's shader is handed each sprite's gradients.
`large-sprites`, `large-bilinear-sprites` and `region-repeat` went from 70, 1,922 and 7 pixels
differing to none, and four suites of long sprites are kept to hold the rule (`long-sprites`
and its neighbours: one S sprite of 512 differs, in one column). A sprite that maps a texture
one texel to a pixel, over a size that isn't a power of two, lands just short of every texel and
shows the one before, as PS2SDK's `bigtex` sample does.

### Bilinear filtering

Confirmed on every pixel of the 128 small sprites:

- Texel centres sit at half a texel, so the filter starts from `u - 0.5` and `v - 0.5`.
- The left and top texels are those coordinates rounded down, and the weights are the four
  bits below: `wu = floor(frac(u - 0.5) * 16)`, and the same for `wv`.
- Each channel is filtered across first, each row cut to a whole number, and then down:
  `top = (c00 * (16 - wu) + c10 * wu) >> 4`, `bottom` the same of `c01` and `c11`, and the
  channel `(top * (16 - wv) + bottom * wv) >> 4`.

The last was `>> 8` once at the end until 2026-11-28, which every suite then kept agreed with:
their textures, the checker and the one holding each texel's own coordinates, vary one way
only in each channel, and for those the two are the same. A texture of random colours
(`bilinear-order.py`, `bilinear-random-texels`) tells them apart: of 16,384 sprites each at
a U and V of its own, one shift at the end gets 5,576 and across-then-down all of them; down
first gets 7,969, and rounding the middle step under 3,000. It was looked for because random
triangles over the marked mipmap levels, where a level's texels are blended with the marked
ones beside it, stayed one step off in 116 pixels.

### Texture coordinates on triangles

**Measured, 2026-11-14,** with `uv-ramps` and `st-ramps`, U or S rising and V or T falling 13
texels across 416 pixels, in shallow-ramps' bands, over the coordinate texture:

- **U and V** step as a plain plane from the leftmost vertex of the triangle, mirrored as colour's
  is when the middle vertex is left of the long edge, with gradients through the reciprocal of
  the doubled area that sprites take of their width (above: interpolated from the centre of the
  area's bucket; `bilinear-uv` went from 21 pixels differing to 1 with it, and `region-clamp`
  to none, where a 40-bit truncated reciprocal had stood), cut toward zero to 11 bits below the
  point in sixteenths of a texel. No
  blocks: every pixel of `uv-ramps` and `texture-uv` matches so, where 12 bits or more, or the
  exact plane, miss hundreds, and `bilinear-uv` goes from 80 pixels differing to 22.
- **S and T,** with Q of 1, fall just short of a whole texel where the exact plane lands on one,
  away from the first vertex, as a truncated reciprocal makes them: every pixel of `st-ramps`.
  Where Q varies too, "S, T and Q" below has the rest.

### S, T and Q

**Measured 2026-11-28,** with long ramps as for sprites (`st_ramps.py`, `q_ramps.py`), and with
frames of 16,384 sprites 4 pixels wide, each with one S and one Q of its own (`stq_grid.py`),
which give the GS's S / Q for thousands of chosen pairs a run. The GS doesn't divide. All of
this is the console's to the last bit on every kept suite that draws with S, T and Q at a fixed
level of detail: the grids, the ramps, and random triangles with every mix of signs.

- **One exponent for all three.** A primitive's S, T and Q are held as fixed-point numbers at
  the exponent of the largest of them (a sprite's Q being its second vertex's), each cut to 15
  bits from there. So a Q of 1.7 keeps 12 of its bits beside an S of 8 or more and 13 beside one
  of 4.
- **The last 8 bits of S's and T's mantissas are gone first.** The ST register keeps 24 bits
  of each float, as the manual says. It shows with a negative S, whose cut toward minus
  infinity those bits would otherwise take one further (`stq-grid-far`: 914 of 16,384 sprites
  differ if they're kept).
- **Q is made positive.** Where a vertex's Q is negative, minus zero included, its S, T and Q are
  negated. A negative S or T is then cut to its 15 bits toward minus infinity, as two's
  complement cuts (`stq-negative.py`: all 16,384 pairs of a grid with every mix of signs, where
  cutting toward zero gets 263 of the 4,096 with S alone negative).
- **Across a triangle** each steps as on a sprite, through the reciprocal of the doubled area,
  the gradient for a sixteenth of a pixel cut toward zero to 4 units of that fixed point. Between
  vertices each is held two bits finer than at one, to 17 bits from the exponent's first; a
  negative S is cut to those toward minus infinity too.
- **1/Q is a line from a table.** The top 16 bits of Q, counted from its own first, are used:
  the first is its mantissa's 1, the next 7 choose one of 128 lines, and the last 8 a place
  along it. A line is a start, 17 bits in halves of the reciprocal's last place, and a fall
  across its 1/128, 8 bits in the same halves: the reciprocal is
  `(64 * start - fall * place - 1) >> 7`, 16 bits (17 for a mantissa of exactly 1).
  [tables/gs-reciprocal-lines.csv](../hardware/tables/gs-reciprocal-lines.csv) has the 128 lines as read off
  the console, and [tables/gs_texturing.py](../hardware/tables/gs_texturing.py) all of this section as a
  program, held to the console's answers.
  The falls are the exact reciprocal's fall to the nearest half; the starts sit up to 2 halves
  above the exact reciprocal and up to 1 below, by no rule found, and aren't where the line
  before ends.
- **U is S times that, cut toward zero,** and V the same with T: the top 15 bits of S, counted
  from its own first, times the reciprocal, shifted down. A negative S goes in as its size and
  the sign is put back after.
- **The coordinate has 16 bits.** An S / Q of 2,048 texels or more, or of -2,048 or less, isn't
  wrapped: nearest reads texel 2,047 or -2,048, and bilinear filtering starts from 2,047 15/16
  or -2,048 exactly, with no half texel taken off. Any S but zero over a Q of zero, or over one
  too small to keep a bit beside it, goes to the end its sign says; zero over zero is zero
  (`far-coordinates.py`, `zero-q.py`; `stq-grid-far`, `stq-grid-far-nearest`).

**How the table was read.** An S / Q near 1 over the 64-texel texture shows the reciprocal only
to 32 of its units a sixteenth of a texel, so the first reading, 128 values of S against each
entry, left 8 entries with two candidates and gave no slopes. Two changes made a sixteenth 2 to 4
units: S 16 times Q, which leaves Q 11 bits (`q-slopes.py`: the slopes weren't the entries'
differences, and no one rounding of them fitted), and then a texture 1,024 texels wide, which
gives the same at all 15 bits of Q (`q-lines.py`: 128 places along each line, 4 values of S at
each, 65,536 pairs). Every line then had one start and one fall that fitted all its places.
`stq-grid-lines` and `stq-grid-lines-2` are 32,768 more pairs, Q's 15 bits and the exponent
drawn at random, and matched when first run.

**How Q's 17 bits were found.** With the division exact, each pixel of a ramp of Q
(`st-q-ramps`) says which mantissas Q can have had there (`q-gradient.py`). The pixels where
Q's first bit was two below the exponent's all fitted; where it was higher, U came out a
sixteenth low at one pixel in fifty, and where it was lower, high at one in eight. That's what a
value held on a fixed grid does when its top 15 bits are taken: Q on a grid two bits finer than
the vertices', with 16 bits taken, fitted 82,637 of 82,642 pixels. V, which the same ramps hold
at half a texel exactly, then said T is held as finely.

**Not known:** Q's gradient where it's steep (2 pixels of `st-q-ramps-floats`); what a
triangle whose Q changes sign draws; the end of the range past level 0.

### Alpha blending

Confirmed in every pixel of 128 sprites blended over random backgrounds, with every choice of
A, B, C and D, random FIX, COLCLAMP, PABE and FBA (131,072 pixels): each colour channel is

    ((A - B) * C >> 7) + D

where A, B and D are the source's channel, the destination's or zero, and C is the source's
alpha, the destination's or FIX. The shift rounds toward minus infinity, so a negative
difference stays negative. Then COLCLAMP clamps each channel to 0 to 255, or with it off, keeps
the low 8 bits. With PABE on, a source whose alpha is below 0x80 isn't blended. The destination
is read as 32 bits: a CT24 frame's alpha reads as 0x80, and a CT16 frame's channels as their 5
bits shifted up, its alpha as 0x80 or 0.

### The alpha and destination alpha tests

Confirmed in every pixel of 128 cells of sprites with every alpha test method, reference and
failure mode, and the destination alpha test either way, over a random frame and Z buffer, both
read back (262,144 values):

- The alpha test compares the alpha after texturing and fog.
- When it fails, AFAIL 0 writes nothing; 1, the frame but not Z; 2, Z but not the frame; and 3,
  the frame's colour but neither its alpha nor Z.
- The destination alpha test, unless the frame is CT24, compares the frame's alpha bit (bit 31,
  or a CT16 pixel's bit 15) with DATM, before the depth test, and fails to write anything.

### Dithering

Confirmed in every pixel of 128 cells of flat sprites into a CT16 frame, with random DIMX and
COLCLAMP (65,536 pixels): DIMX's entry for the pixel's position, (y mod 4, x mod 4), sign-extended
from 3 bits, is added to red, green and blue before COLCLAMP clamps or wraps them, and the result
is then cut to 5 bits a channel.

### Fog

Measured, and the rule the manual implies is wrong. With fog value F and the fog colour FOGCOL,
each colour channel C becomes

    (F * C + (256 - F) * FOGCOL) >> 8

That is, FOGCOL weighs 256 - F, not 255 - F, and the sum is rounded down once rather than each
product on its own. It matched all 12,288 channels of rows of flat fogged sprites, where
((F * C) >> 8) + (((255 - F) * FOGCOL) >> 8) matched 2,217. On Gouraud triangles, where F also
varies across the triangle, the remaining differences come from interpolating F, as with
colour.

On those triangles the misses were never fog's arithmetic: a fogged triangle steps colour and
fog in blocks of 4, not 8 ("Gouraud colour" above), and with that `fog` matches all but 12 of
131,072 pixels. Keeping any of colour's or fog's fraction into the blend does far worse
(`experiments/models/fog-fraction.py`): both are whole numbers by then.

### Lines

Measured with `lines` and `lines-2`, a flat line in each of 256 cells from anywhere in a pixel to
anywhere, and `gouraud-lines` and `steep-gouraud-lines`, long Gouraud lines along the rows and
down the columns, either way.

**Coverage.** A line draws one pixel at each whole position along its longer axis (y when the
two are equal): the pixel nearest the line there, halves rounding up. That pixel is drawn if the
line reaches that position, or starts inside the pixel's diamond, the points within half a pixel
of its sample point by |dx| + |dy|; but not if the line ends inside it, so strips join without
drawing a pixel twice. A point exactly on the diamond's right-hand edges is outside it. This gives
255 of the 256 lines exactly; the other differs by one pixel, also on a diamond's edge. Rounding
the ends to whole pixels and stepping between them, which the emulator did before, got the end
pixels wrong in two lines of three.

**Colour.** A Gouraud line is shaded by the triangles' rule ("Gouraud colour") along its longer
axis, from its first vertex: the gradient through a reciprocal of its length with 8 significant
bits, cut to 10 bits between blocks and 4 inside them. Along a row, blocks are 8 pixels anchored
at their third, from the first vertex's x up to a whole pixel and down to an even one, and a line
drawn leftward is worked out as its mirror image, as a triangle with its middle vertex on the
left is. Down a column, blocks are pairs of rows anchored at their first in the line's direction:
the top row going down, the bottom one going up. That gives 99.7% of rightward lines' colour
values and 99.9% of leftward and steep lines', against 82% for the exact line, rounded down.
`GsShading` holds it, so both renderers draw by it.

Points cover the pixel their vertex rounds to, as the emulator had it. Triangle strips and fans
cover what their triangles would.

### Mipmaps

Measured with `marked-mipmaps` and `marked-bilinear-mipmaps`: textured triangles over seven
levels, each in a 64x64 area of its own whose texels outside the level are marked (red and green
of 255), with every minifying filter, the level fixed by K or worked out from Q.

**Bilinear filtering of a level under 8 texels across reads past its edge** (2026-11-28,
`small-wrap.py`, `mip-wrap.py`; `small-texture-edges`). With REPEAT, the second texel of each
bilinear pair is the first, wrapped at the level's size, plus one, wrapped at 8 texels where
the level is smaller than that. So a texture 1, 2 or 4 texels wide or tall, or a level that
size of a larger one, blends its last column or row with the one just past it in memory, not
with its first, and a level 1 texel wide filters texel 0 with the texel beside it everywhere.
Levels 8 across and more wrap as they should, and CLAMP is as it should be at every size.

It was first written here, on 2026-11-14, as the second texel wrapping at level 0's size, from
the marked levels' small ones; a sprite at the edges of levels 1 to 3 of a 64-texel texture
showed those wrap properly. And the small textures were found by accident: a texture 1,024
texels by 2, drawn with V on the line between its rows, came back at half its red.

**The level of detail, solved for sprites 2026-11-28.** With Q exact (see "S, T and Q"), frames
of 16,384 sprites, each with one Q, over the marked levels with MMIN of 3, which blends two
levels by the level of detail's fraction, give the level of detail itself in sixteenths for
every 15-bit mantissa of Q (`lod_grid.py`), and then for 64 values of K against each
(`lod_k.py`):

- **Only Q's exponent and the top 7 bits of its mantissa count.** All 128 values of Q in each
  1/128 of the mantissa draw the same level.
- **It is K, less 2^L levels for each doubling of Q, less a step for the mantissa's 1/128,** in
  sixteenths of a level, with nothing else: the same step at every K and every exponent tried
  (-2, 0, 1 and 3; 46,000 sprites).
- **The steps are a table for each L.** L of 3's are 128 log2 of the mantissa to the nearest
  whole number, all 128 of them. L of 2's are half that, rounded up. L of 1's and L of 0's are
  near a quarter and an eighth of it, but aren't any rounding of it, nor of one finer value
  behind all four, and both dip by one at entry 115 of 128, between neighbours that agree. The
  512 steps as read are in [tables/gs-level-of-detail-steps.csv](../hardware/tables/gs-level-of-detail-steps.csv).
- **The level is the level of detail rounded to the nearest,** for the filters that take one
  level (MMIN 2 and 4): every sprite of five frames.

`lod-grid` and `lod-grid-2`, 32,768 sprites with the filter, L, K and Q's exponent drawn at
random, matched when first run with the edge rule above in.

**A triangle's level of detail is worked out once for each 4 pixels by 2 rows,** the blocks
its colour and depth step in, from Q at the block's second pixel on its upper row
(`lod_ramps.py`, `lod_columns.py`; `lod-ramps`, `lod-ramps-down`). Across 128 ramps of Q the
level steps only at one x in four, the block's first, and the pixel where Q itself crosses
into the next 1/128 is one before that to two after, evenly. Down the screen the same, in
pairs of rows.

**Where the triangle doesn't draw that pixel, it's another that it does draw**
(`lod_edges.py`; `lod-edges`, `lod-edges-down`). Triangles whose Q rises exactly 1/128 of its
mantissa a pixel (vertices on whole pixels, a doubled area that's a power of two, so the GS's
plane for Q is exact) make each pixel's level of detail name the pixel its Q was taken at:

- **The column** is the block's second, or the nearest to it that the triangle draws in either
  of the block's rows. So a row that starts in a block's third pixel takes Q there, and a block
  whose first pixel alone is drawn, at the end of a row, takes it at that pixel.
- **The row** is the upper one if the triangle draws that column there, and otherwise the
  lower. A triangle whose first row is an odd one takes that row's Q for it.

Every pixel of 60 such triangles, with slanted edges both ways, flat tops and flat bottoms,
across and turned a quarter. Both renderers take the point so
(`GsShading::level_of_detail_q_at()`).

With the block and its point, `q-ramps` went from 496 pixels differing to none, `game-filters`
from 397 to none, `marked-mipmaps` from 777 to 22 and `marked-bilinear-mipmaps` from 883 to 94.

Before 2026-11-28 this was "one level per 2x2 block, from its top right pixel, log2|Q| cut to
8 bits and the level raised by 9/256": a fit to the crossings in `q-ramps`, which stood in for
the table's rounding and for half of each block.

The 116 pixels then left, each one step of colour off, were bilinear filtering's own rounding
("Bilinear filtering"); with that, both suites match fully.

### Filters without mipmaps

With MXL of 0, a PS2 filters by MMAG at any level of detail, whatever MMIN says (`game-filters`,
2026-11-14: every texture filter setting games use, a cell each, over the marked levels). A
texture with MMAG linear and MMIN nearest, as Katamari Damacy's floor is, is filtered linearly
even where the level of detail says it's minified. The renderers had used MMIN there: the suite
went from 1,091 pixels differing to 414, all of the rest in mipmapped cells whose level comes
from Q, the level of detail's own misses.

### Every setting games use, held to the console

Suites built from the games' census, a cell or a pair of buffers for each setting games use
(2026-11-14): `game-primitives` (70 kinds and attribute sets), `game-tests` (31 pixel tests),
`game-filters` (21 filter settings), `game-textures` (26 formats, functions and palettes) and
`game-buffers` (30 frame and Z buffer setups). Later censuses added suites of their own, so that
the first keep their answers: the `-2` suites (2026-11-16), and `game-tests-3` (2026-11-20), the
alpha test NEVER with failed pixels writing only the frame and the depth test GREATER, as Tekken
Tag Tournament's fights draw, which matches in every pixel. All match the console but for what's
described elsewhere here (Gouraud colour's remaining steps, AA1's corners, levels of detail from
Q) and one thing:

- **A 16-bit frame over a 24-bit Z buffer** (`frame-PSMCT16 depth-PSMZ24`, as Gran Turismo 4
  draws): the console writes Z for only half of a 32 by 32 square of pixels, a solid half of
  the Z page as read back, where the emulator writes all of it. Taking the Z buffer as PSMZ16 or
  PSMZ16S under a 16-bit frame does worse.

  Points whose Z names them (`z-under-16-bit-frames` and `-2`) show why: under a PSMCT16 frame,
  a PSMZ24 or PSMZ32 buffer is addressed otherwise, so that rows 16 apart share words. Rows 16 to
  31 land where rows 0 to 15 belong in the usual layout, and, drawn later, write over them; rows
  48 to 63 land where the usual layout puts nothing, over rows 32 to 47. Every Z is written
  whole, nothing lands outside the buffer's two pages, and it's the same wherever the frame is
  and for PSMZ24 and PSMZ32 alike. With a PSMCT32 frame the same points land as expected.

  `z-under-16-bit-frames-3` pins the rule down. The Z buffer keeps its own block layout but is
  paged as the frame is, so a 64 by 64 page of pixels holds only 8KB of Z: pixel (x, y)'s Z
  goes where the usual layout keeps (x', y'), with x' = x with bit 5 taken from y, and y' = y
  with bit 4 taken from x's bit 5. Rows 16 apart, in the same column, share a Z, and nothing
  else does. A PSMCT16S frame doesn't do this (`game-buffers`). The renderers fold Z this way
  (`z_folded()` and `fold_z()` in `gs/gs_renderer.h`), and every Z suite and `game-buffers`
  match the console. Since the two rows' depth tests and writes depend on each other, order
  matters: the draw thread draws such a primitive whole instead of in bands, and the GPU
  renderer draws a batch holding one in 16 by 32 tiles, each invocation taking a pixel and the
  one 16 rows below, upper first, primitive by primitive, as the CPU does.

### Texture formats and functions

Measured with `texture-formats`, sprites over random textures of every format (PSMCT32, 24, 16
and 16S, PSMT8, PSMT4, and PSMT8H, PSMT4HL and PSMT4HH in the upper bits of 32-bit pixels), the
paletted ones through random 32- and 16-bit palettes in CSM1's layout, with TEXA's alpha expansion
varied; and `texture-functions`, every texture function with the texture's alpha and without,
over Gouraud triangles and flat sprites, half of them blended. The formats, palettes and alpha
expansion match a PS2's in every pixel, and MODULATE, DECAL, HIGHLIGHT and HIGHLIGHT2 in every
pixel of the sprites; triangles differ only by Gouraud colour's steps.

### Other modes

These match a PS2's apart from what's already described above:

- **24-bit frames and Z buffers** (`frame-24`): drawing leaves the alpha bytes of a PSMCT24 frame
  and the top byte of a PSMZ24 buffer as they were. Colour and Z differ only by the Gouraud and
  depth steps above.
- **Context 2** (`context-2`): every register of the second context, chosen by PRIM's CTXT, with
  context 1 set to draw nothing.
- **REGION_CLAMP and REGION_REPEAT** (`region-clamp`, `region-repeat`): off by one in a few
  pixels, from texture coordinates' interpolation.
- **Frame masks and scanline masks** (`frame-masks`): FBMSK random, all ones and none, with
  every SCANMSK, over a random frame.
- **(Cs - Cd) * FIX + Cd** (`blend-fix`), with random FIX over a random frame.
- **Frames in PSMZ24 and PSMCT16S, and a PSMZ16S Z buffer** (`z-formats`), once the Z buffer's
  layout above was right.
- **AA1** (`antialiased`): see "Antialiasing" below.

### Antialiasing

Measured with `antialiased` (flat AA1 lines and triangles, blended and not, over a random frame),
`antialiased-2` and `z-antialiased-2` (every kind of primitive with AA1, flat, blended, Gouraud
and fogged, the Z buffer read back too) and the PS2SDK cube frame, 2026-11-15:

- **Coverage is a distance across the minor axis, not an area.** A triangle's pixels whose
  centres are inside it cover 128. It also draws the pixels whose centres are less than a pixel
  outside an edge, measured across the edge's minor axis (along x for an edge steeper than 45°,
  along y otherwise), beside the edge's run along its major axis; each covers 128 + 128·d,
  rounded down, d being that negative distance, from the edge it's furthest outside. 128·d
  fits the console's coverage to within 0.3 of a step; the pixel's area doesn't fit at all.
- **A line spreads across its minor axis.** For each column (or row) the line draws, every pixel
  whose centre is less than a pixel from the line across its minor axis covers 128 − 128·|d|,
  rounded down: two pixels, or one where the line passes through a centre.
- **Without ABE, AA1 blends all the same, by ALPHA, with coverage as the pixel's alpha.** With
  ALPHA left at (Cs − Cd)·As + Cd each pixel becomes (Cs − Cd)·coverage >> 7 + Cd, which is how
  it was first measured; but it's ALPHA's own A, B, C and D that are used, with the coverage
  where the source's alpha would be, the destination's alpha or FIX where C names them, and
  COLCLAMP after. So with ALPHA at (0 − Cs)·FIX + 0 a triangle's inside comes out black
  (`game-primitives`, 2026-11-28: of 845 inside pixels in ten cells with AA1, no ABE and a
  random ALPHA, the formula gives 806 and the source colour 9, and the rest lie where a fan's
  triangles overlap). The coverage is written as alpha, 0x80 inside, whatever the vertex alpha.
- **With ABE, coverage replaces an alpha of exactly 0x80 on the edges, and nothing else.** The
  extra pixels are drawn, and every pixel blends as ALPHA says with its own alpha and writes it,
  as without AA1; except that an edge's pixel whose alpha is 0x80, as an opaque texture's is,
  blends with its coverage and writes that. Found on `game-primitives`' textured strips, whose
  edges the console wrote with alphas of 0x05 to 0x7C where the texture's is 0x80; scaling every
  alpha by the coverage, or replacing every one, makes `antialiased` six times worse.
- **The fringe is tested against Z but doesn't write it.** The cube's faces meet along edges
  each fringes, and with the fringe writing Z the second face's fringe failed the test: 607 of
  the frame's pixels differed, and without it 61.
- **A line with AA1 writes no Z at all**, where a triangle's own pixels do (`z-antialiased-2`:
  the emulator had written 1,014 Z values the console didn't).
- **Points and sprites ignore AA1.** In every variant they match the same primitives without
  it, pixel for pixel, as Gran Turismo 4's AA1 points draw.

Both renderers do this for lines and triangles (`draw_antialiased()` and the shader's
`fringe_coverage()` and `line_coverage()`), row by row with each triangle's own pixels.
`antialiased` went from 6,344 pixels differing to 383, all where triangles' corners and lines'
ends are, and the cube from 665 to 61; `antialiased-2` differs in 763, mostly the Gouraud
colour rule's known steps, inside triangles and just outside them, and the corners. The GPU bins
an AA1 line two pixels past its ends rather than one, since a column the diamond rule draws past
an end spreads to the pixel beyond. Not known: how the corners and ends are decided, and whether
a line's pixels are tested against Z.

**A line's coverage isn't quite 128 less the distance** (2026-11-28, `aa_ends.py`,
`aa-coverage.py`: frames of 512 flat AA1 lines without ABE over a cleared frame, where the
alpha written is each pixel's coverage). Measured, and not yet a rule:

- **A line along a row's centre covers 127 of its pixels,** not 128, and nothing of the rows
  beside it.
- **A level line f sixteenths below a row's centre** covers 127 − 8f of that row and 8f − 1
  of the next, 126 between them, where 128 − 128·d gives 128 − 8f and 8f. From f of 8 up, the
  first is one more on about half the lines, by the line and not by the pixel; neither its
  length nor where its ends fall in their pixels says which.
- **On lines at any slope** the two pixels of a column come to 127 in 3,035 of 3,284 columns,
  126 in 152 and 128 in 97. 127 less the distance in 128ths, cut down, gives 6,310 of 6,572
  pixels, and 128 less it 6,178; the distance through the reciprocal the GS takes of a line's
  length, at any precision, gives 6,164. What's left is one step either way.
- **At the ends,** 43 pixels of 512 lines differ by more than a step.

Taking 127 less the distance in the renderers puts the level lines right (370 of 512 lines
whole, from 11) but `antialiased-2`, whose lines are blended, Gouraud and fogged, goes from 675
pixels differing to 733, so it isn't in: the rule that fits both isn't found.

### FIX

PRIM's bit 10, which the manual calls fragment value control. On a Gouraud line it holds the
colour and alpha at the **first** vertex's for the whole line, where flat shading takes the
last's (`game-primitives`' `LINE_STRIP IIP ABE AA1 CTXT-2 FIX`, 2026-11-28: each segment of the
strip came back with its first vertex's alpha at every pixel; 173 pixels differing became 2).
Not measured: FIX on triangles, and whether it holds fog, Z and texture coordinates too. Points
and sprites draw the same with it, having nothing to step.

### Whole frames

`ps2emu --record-gs <file>@<frames>` records every GS register write a program makes, up to so
many FINISH writes, and `scripts/gs-frame` plays the recording on the PS2 and in the emulator,
after clearing all of VRAM, then compares all of VRAM. A recording from a saved state starts
with VRAM's contents and the drawing registers, so the PS2 starts where the emulator was; the
GS's CLUT buffer isn't restored. The PS2's answers stay in `build/gsframe`, since a game's hold
its VRAM, unless `--save` keeps them in `tests/hardware/results`, as for these. Recorded from
PS2SDK's draw samples (`scripts/ps2sdk-samples`):

- **vu1**, textured cubes drawn through VU1: all 4 MB of VRAM match.
- **cube**, flat-coloured with AA1 set: everything matches but 61 pixels along the edges
  (665 before AA1 was modelled, "Antialiasing" above), where the GS antialiases. An edge pixel takes its coverage as alpha, blends the colour toward what's
  there by it, and stores the coverage in the alpha channel; a face's pixel at 0x6F coverage of
  0x80 blue over black came out as blue 0x6F, alpha 0x6F.
- **teapot**, Gouraud-shaded and blended: about 3% of pixels differ by one step in one channel,
  the colour interpolation's ±1 above.
- **texture**: after a screen clear whose sprites run off the right of the 2048-pixel window, a
  read back from local memory moves nothing, though FINISH arrives. Why isn't known.

### Z formats as textures, and formats that aren't

The `odd-textures` suite samples textures in each Z format, as Gran Turismo 4 samples its
PSMZ24 depth buffer with MODULATE, and in format 0x09, which Final Fantasy X sends, and makes a
transfer in format 0x3F, which Ōkami sends.

- **PSMZ32, PSMZ24, PSMZ16 and PSMZ16S read as textures** as PSMCT32, PSMCT24, PSMCT16 and
  PSMCT16S do, alpha expanded by TEXA, under DECAL and MODULATE. All match.
- **Format 0x09 is sampled as PSMCT24,** every pixel of eight cells; the emulator had drawn
  nothing. It now reads it so; the census still records the 0x09 written.
- **A transfer in format 0x3F writes something,** but by no rule found: of a 64 by 16 transfer
  of 32-bit words, 124 pixels in an 8 by 16 corner, each only its top byte, both nibbles the
  same. No real format's layout matches. The emulator writes nothing; it's measured, not
  modelled.

## Open

- **Gouraud colour's remaining steps:** 0.07% of random triangles' values still differ by one,
  plain, textured or fogged.
- **How depth's 32-bit reciprocal rounds** where it's within a tenth of a half, and the
  interpolation's own arithmetic, which the 256 entries' under-or-over stands in for.
- **Where the starts of the 1/Q table's lines come from,** Q's gradient where it's steep, and
  a triangle whose Q changes sign ("S, T and Q"); whether REGION_REPEAT wraps bilinear's second
  texel at 8 too.
- **Where the level of detail's steps for L of 0 and 1 come from** ("Mipmaps").
- **Texture coordinates off by one in a few pixels,** under bilinear filtering and the region
  modes.
- **Z, fog and texture coordinates along lines.**
- **How AA1 works a line's coverage out to its last step, and decides a triangle's corners and a
  line's ends** ("Antialiasing" has what the line grids measured); whether an AA1 line's pixels
  are tested against Z.
- **What a transfer in format 0x3F writes,** and where.
- **Why a read back stops working after sprites drawn past the window's right edge.**
- **PAL's and 240p's timing,** untested.
