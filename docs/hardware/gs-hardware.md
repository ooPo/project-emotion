# The GS

What a PlayStation 2's Graphics Synthesizer does where the GS User's Manual stops: which pixels a
primitive covers and what values it gives them, measured by drawing on a console and reading VRAM
back; and what the BIOS and games showed about its memory, registers and display. It's written
for anyone writing homebrew or an emulator. How packets reach the GS, through the GIF and its
paths, is in [vif-hardware.md](vif-hardware.md#the-gif).

This page states each rule once, as it stands. How each was found, with what was tried first, is
told in [discoveries.md](../discoveries.md) and, at length, in the page this one replaced,
[history/gs-notebook.md](../history/gs-notebook.md). How closely the emulator follows each is in
[accuracy-status.md](../accuracy-status.md), suite by suite.

Each fact says how it's known:

- **Measured:** on a console, by `scripts/gs-probe` or `scripts/gs-frame`. Everything under
  [Findings](#findings) is measured unless it says otherwise, and each section names the suites
  that hold it, whose answers are in `tests/hardware/results`.
- **Manual:** stated in the GS User's Manual.
- **Observed:** in what the BIOS, gsKit's samples or games do on the emulator.
- **Recalled:** from PCSX2, as remembered, and not checked on the console.

Everything here was measured on one console, a SCPH-30001 ([which one, exactly](README.md#the-console)),
a networked PS2 running ps2link. Nothing has been checked on a second: a table below is this
GS's, revision 0x15, and may not be every GS's.

Fixed point is written as in the manual: a vertex is in 12.4, so "sixteenths" are of a pixel, or
of a texel for U and V. "Cut" means bits dropped: toward zero unless it says otherwise.

## How it's measured

1. **Commands.** `scripts/gs-probe` writes a list of GS register writes and VRAM reads to a
   file, `probe.cmd`. A suite clears a 512x256 PSMCT32 frame at the start of VRAM, then draws one
   primitive into each of 128 cells of 32x32 pixels, each with its own scissor, so the primitives
   can't touch each other; or, for arithmetic, a grid of 16,384 sprites 4 pixels by 2, each with
   constants of its own. Every register a draw depends on is set first; nothing is left as the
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
  were *measured* 2026-12-07: a console gave the emulator's lines and FIELD for each of the
  seven displays its kernel sets, and its own time for them ([discoveries.md](../discoveries.md)).
- **A display that isn't interlaced has a line more, and FIELD stays at 1.** *Measured*
  (Project Tabula's `probes/display.c`, SCPH-30001, 2026-12-07, 29 results). After SetGsCrt
  for NTSC, timer 1 counted 525 lines between every other vertical blank for an interlaced
  display, in fields a line apart, and 526 for one that isn't, in equal fields; the 526 took
  a line's time longer, so a line is as long in both. CSR's FIELD turned over at each field
  of the first and read 1 at every field of the second, whether the interlaced display
  before it was left after an even or an odd number of fields. A scaler measuring the
  console's component signal read 1716 × 525i at 59.94 Hz for the first and 1716 × 263p at
  59.83 Hz for the second, the same line of 15.73 kHz in both. PAL's is taken to follow: *observed,* BIOS 1.60's SetGsCrt writes a SYNCV that sums to 625
  interlaced and 628 not, and those 628 lines are given PAL's line each.
- **The picture starts at DISPLAY's DY,** not straight after blanking. *Observed:* gsKit's `hires`
  counts h-syncs from v-sync to redraw slices of the buffer while it's scanned out, so a picture
  started a few lines late leaves a corrupt row above each slice's boundary.
- **The GS's interrupt is a level, `CSR & ~IMR`, not an edge.** *Observed.* gsKit's `hires` and
  `coverflow` unmask HSINT long after it's set and wait; an interrupt raised only when a flag is
  newly set never comes.
- **GS registers answer byte reads away from their base.** *Observed:* gsKit reads CSR's field
  flag with `lbu` at `0x12001001`.
- **With LCM 0, the level of detail comes from Q even for UV coordinates.** *Manual.* A program
  that leaves Q at 0 selects the minification filter as soon as it has mipmaps.

## Findings

### Which pixels a triangle covers

- Vertices are in 12.4 fixed point, after XYOFFSET is taken away.
- Pixel (x, y) is sampled at exactly (x, y): the whole-number coordinates, not half a pixel
  further on.
- A pixel is covered when its sample point is inside all three edges. A sample exactly on an
  edge counts only for a top edge, horizontal with the inside below it, or a left edge, with the
  inside to its right: the top-left rule.
- The edge test is exact: the edge function `(x1 - x0)(y - y0) - (y1 - y0)(x - x0)` in whole
  sixteenths, with no rounding.
- The scissor then keeps pixels inside its rectangle, both ends included.

Triangle strips and fans cover what their triangles would.

*Held by* `flat-triangles` and every triangle suite: no pixel covered differently in any.

### Which pixels a sprite covers

A sprite covers the pixels whose sample points are inside its rectangle, including its left and
top edges and excluding its right and bottom ones: from `ceil(x0)` up to but not including
`ceil(x1)`, and the same down. Either corner may come first.

*Held by* `sprites` and every sprite suite.

### Gouraud colour

The GS doesn't give the exact plane through the three vertices' colours, rounded down: a fifth
of a random triangle's values differ from that by one. It steps colour in blocks, with gradients
that fall a little short, and this is the rule:

- **Blocks.** Pixels go in blocks of 8 by 2 rows; of 4 by 2 where the triangle is textured
  (TME) or fogged (FGE). Rows pair from an even row.
- **Where blocks start.** Along every pair of rows, blocks start at the same column, set by the
  leftmost vertex: the first column of pixels right of it, down to an even one; or the vertex's
  own column when it's on a whole pixel and the triangle covers a pixel of that column.
- **The gradient.** The change per pixel is the exact one times a reciprocal of the doubled
  area, `(x1 - x0)(y2 - y0) - (x2 - x0)(y1 - y0)` in sixteenths, with 8 significant bits, cut:
  so it falls short by up to 1/128 of itself.
- **Two precisions.** Between blocks, values step by that gradient cut toward zero to 10 bits
  below the point. Inside a block, pixels step by it cut to 4 bits: a gradient of 1/32 a pixel
  doesn't change inside a block at all, and one of 1 a pixel falls 1/16 short each pixel.
- **The anchor.** Each block's value is anchored at its third pixel, worked out from the
  leftmost vertex with the 10-bit gradients; the pixels before and after step back and on from
  there. The anchor is on the pair's top row when the leftmost vertex is the top one, and on its
  bottom row otherwise, the other row stepping from it by the vertical gradient cut to 4 bits.
- **The anchor's products are cut too,** each toward zero to 10 bits. The anchor is the
  leftmost vertex's value plus the 10-bit gradients times the distances to it. Across, the
  distance is to the anchor's column. Down, it's to the anchor row that is the vertex's own
  row of pixels or the next one, whichever of the two anchors are on; rows beyond add whole
  steps of the gradient, which lose nothing. With the products left whole, as the rule had
  them until 2026-12-02, each of its 1,216 misses in the ramp suites had a value within a
  1/1024th of a whole number; cut this way none is left (`gouraud/anchor.py`,
  `yproduct.py`).
- **Mirroring.** All of that is for a triangle whose middle vertex, by height, is right of the
  long edge from its top vertex to its bottom one. One whose middle vertex is on the left comes
  out as its mirror image would: as if pixel x were 1 - x, the blocks laid out, rounded and
  anchored from the right, starting at the next whole pixel above the mirrored leftmost vertex
  even when that's already whole. A triangle with a flat top or a flat bottom isn't mirrored.
- **The result** is held to a byte and no closer. Where the stepping runs past the vertices'
  own values, a PS2 gives what it comes to: one below the smallest on a triangle whose
  leftmost vertex is its lowest, since the cut gradients carry the anchor a little short on
  the way up. In all 885 pixels of the ramp suites where the rule's value falls outside the
  vertices' the console has it and not the nearest vertex's (`gouraud/clamp.py`, 2026-12-02).
  The same goes for a line's colour, for depth, held to 32 bits, and for U, V, S, T and Q.

Fog is a fifth channel by the same rule. The result doesn't depend on the order the vertices
are sent in, nor on where the triangle is.

*Held by* the ramp suites (`shallow-ramps`, `vertical-ramps`, `slanted-ramps`,
`left-slanted-ramps`, `bent-left-ramps`, `bottom-left-ramps`, `edge-slope-ramps` and their
variants), `gouraud-triangles`, `invariance`, `fog`: every pixel of every one.
`scripts/gs-interpolation` scores a rule against every suite at once.

### Depth

Z is closer to the exact plane than colour, never more than one from it, and steps by a rule of
its own on colour's layout:

- **Groups of 4, on colour's start.** From where colour's blocks start, every 4 pixels make a
  group, and rows pair as colour's do, mirrored when colour is.
- **A chain through each group's third pixel,** worked out from the leftmost vertex with the
  gradients below, each cut toward zero to 10 bits.
- **Steps out from the anchor.** The gradient is first cut toward zero to 6 bits. The fourth
  pixel then steps on by it cut down to 4 bits; the second steps back by it cut up to 4; the
  first steps back by twice it, cut up, not by two steps. The pair's other row steps by the
  vertical gradient cut toward zero to 4 bits.

**The gradients.**

- **Differences in Z are taken from the triangle's third vertex,** the one that sets it
  drawing. Each combines with the other vertex's edge: across, dp · yq − dq · yp over the
  doubled area, the y's being the edges' heights from that vertex. A difference's sign is kept
  apart from its size: halves are of sizes, and every cut is toward zero.
- **Both differences under 2^16 in size: one product.** Their combination goes through the
  setup reciprocal of the doubled area (below), and is cut toward zero to 10 bits.
- **Either 2^16 or more: two products.** The upper halves of the differences' sizes combine
  with the edges, and the lower halves separately; each combination is multiplied by a
  reciprocal of the area of 32 significant bits (below), and cut toward zero to 10 bits, and
  the step is the two added. So it can be one less than the exact gradient cut once,
  and one more where the two combinations have opposite signs.

**The setup reciprocal.** One reciprocal serves a sprite's width, a line's length and a
triangle's doubled area, for depth and for texture coordinates:

- Take the value's top 9 bits and replace everything below with a half: that's the centre c of
  its bucket, 4104 for any value from 4096 to 4111, and w + 1/2 for a value w of 9 bits or
  fewer. A power of two is its own centre.
- The reciprocal is the tangent to 1/w at c: `R = (2c − w) / c²`. It falls short of 1/w by
  (w − c)²/c³: nothing at the centre, most at a bucket's ends, a part in 2^18 at worst.
- The line starts from a table's entry for c, 1/c to 32 significant bits. For 99 of the 256
  centres that entry is just under 1/c, and for the rest at or over it, so an area that is its
  bucket's centre keeps a gradient that comes out whole only where its entry isn't under.
  [tables/gs-setup-reciprocal.csv](tables/gs-setup-reciprocal.csv) has the 256 answers.

**The 32-bit reciprocal.** *Measured* on 46,000 areas, 80 or more in each bucket
(`experiments/2026-12-03/depth-reciprocal`). It is a whole number of 32 bits, the one just
under 1/d or the one just over, and which isn't rounding:

- **It goes by the area's leading bits alone.** An area and the same area doubled or
  quadrupled take the same side (378 pairs).
- **At a bucket's centre it is the setup table's entry,** under or over, for all 256.
- **Within a bucket it follows a line whose slope is a whole number.** The true reciprocal
  falls by B = 2^42 / (2b + 1)² last places across bucket b (its top 9 bits, 256 to 511). The
  console's falls by a whole number, either the one below B or the one above; fitted freely,
  162 of 163 buckets' slopes came within a tenth of a whole number. So the point where the
  reciprocal turns from under to over, as 1/d's fraction in the 32nd bit, drifts across the
  bucket by that whole number less B: up to nine tenths of a last place.
- **The curve of 1/d is added exactly, but for its fourth power.** Buckets with a thousand
  areas want no correction to the square's or the cube's coefficient; the turning point
  bows by p⁴ · 2^45 / (2b + 1)^5, p the place from -1/2 to 1/2, which is what a series
  stopped at the cube leaves.
- **Each bucket has its own whole number and its own offset.** Which whole number isn't B's
  rounding: buckets take the lower one with B's fraction as high as 0.56 and the upper with
  it as low as 0.17. The offsets run from 0.29 to 0.61. Neither fits a formula tried, so
  they look like a table's contents;
  [tables/gs-depth-reciprocal.csv](tables/gs-depth-reciprocal.csv) has both, read off the
  console.
- **A scatter of about 0.04 of a last place is left,** which follows no single bit of the
  area. The rule gets 97% of the areas asked (96.6% of areas a bucket's fit wasn't shown),
  where rounding to nearest gets 89%.

**The depth test and the buffers.**

- **With the depth test off, nothing writes Z.** TEST's ZTE of 0 passes every pixel, whatever
  ZTST says, NEVER included, but no pixel writes the Z buffer, even with ZBUF's mask clear.
  Final Fantasy X draws millions of primitives so.
- **With the frame in a Z format, the Z buffer is laid out as a colour buffer.** A Z format's
  blocks are its colour twin's, renumbered (block XOR 24). With FRAME's own format a Z one, the
  GS writes Z through the colour layout: the Z for pixel (0, 0) lands where PSMCT32's pixel
  (0, 0) is. The Z buffer is always laid out the other way from the frame. Gran Turismo 4 draws
  into PSMZ24 frames.
- **A PSMCT16 frame folds a 24- or 32-bit Z buffer.** See
  ["Every setting games use"](#every-setting-games-use-held-to-the-console).

*Held by* the `z-` suites (each colour ramp suite drawn as depth), `z-step-ramps`,
`z-two-edge-ramps`, `z-reciprocal-sweep`, `depth`, `depth-ramps`, `depth-tests`, `z-formats`.

### Texture coordinates on sprites

- U and V step from the sprite's **first vertex**, the one sent first, not the top-left one.
- **A gradient, then steps.** The gradient for a sixteenth of a pixel is the change in U, in
  sixteenths of a texel, times the setup reciprocal of the width (see "Depth"), cut toward zero
  to 15 bits below the point. A pixel's U is the first vertex's plus that gradient times its
  distance, rounded down, and the texel is that rounded down. V and the height go the same way.

So the gradient is a hair smaller than the exact one unless the width is a power of two or a
bucket's centre, and a coordinate that would land exactly on a texel boundary lands just short of
it, toward the first vertex. A sprite that maps a texture one texel to a pixel over a size that
isn't a power of two shows the texel before at each one, as PS2SDK's `bigtex` sample does.

**S and T on sprites** step the same way, each first held as "S, T and Q" below says. The
gradient for a sixteenth of a pixel is cut toward zero to 4 units of that fixed point: half the
last bit of the largest value's 24-bit float, for a whole pixel.

*Held by* `texture-sprites`, `bilinear-sprites`, `large-sprites`, `large-bilinear-sprites`,
`long-sprites` and its three neighbours, `unit-sprites`.

### Bilinear filtering

- Texel centres sit at half a texel, so the filter starts from `u - 8` and `v - 8`, in
  sixteenths.
- The left and top texels are those coordinates rounded down to a texel, and the weights are the
  four bits below: `wu = (u - 8) & 15`, and the same for `wv`.
- Each channel is filtered across first, each row cut to a whole number, and then down:
  `top = (c00 * (16 - wu) + c10 * wu) >> 4`, `bottom` the same of `c01` and `c11`, and the
  channel `(top * (16 - wv) + bottom * wv) >> 4`. One shift by 8 at the end is a step too high
  in two pixels of three, but gives the same number for a texture whose channels each vary one
  way only, which is how it can pass for right.
- **The second texel's wrap.** With REPEAT, the second texel of each pair is the first, wrapped
  at the size of the level being read, plus one, wrapped at 8 texels where the level is smaller
  than that. So a texture 1, 2 or 4 texels wide or tall, or a mipmap level that size, blends its
  last column or row with the one just past it in memory, not with its first; a level 1 texel
  wide filters texel 0 with the texel beside it everywhere. Levels 8 across and more wrap as
  they should, and CLAMP is as it should be at every size.

*Held by* `bilinear-random-texels` (a texture of random colours), `small-texture-edges`, the
`bilinear-` suites, `marked-bilinear-mipmaps`. [tables/gs_texturing.py](tables/gs_texturing.py)
has it as a program.

### Texture coordinates on triangles

- **U and V** step as a plain plane from the leftmost vertex of the triangle, mirrored as
  colour's is, with no blocks. The gradients go through the setup reciprocal of the doubled area
  and are cut toward zero to 11 bits below the point, in sixteenths of a texel, for a pixel.
- **S, T and Q** step the same way, by the next section's rules.

*Held by* `uv-ramps`, `texture-uv`, `bilinear-uv`, `st-ramps`, `st-triangle-ramps`,
`region-clamp`, `region-repeat`.

### S, T and Q

The GS doesn't divide by Q. It multiplies by a reciprocal from a table.

- **The last 8 bits of S's and T's mantissas are gone first.** The ST register keeps 24 bits
  of each float (*manual*). It shows with a negative S, whose cut those bits would otherwise
  take one further.
- **One exponent for all three.** A primitive's S, T and Q are held as fixed point at the
  exponent of the largest of them, each cut to 15 bits from there. So a Q of 1.7 keeps 12 of
  its bits beside an S of 8 or more. A sprite divides by its second vertex's Q alone, but its
  first vertex's Q counts toward the exponent all the same: one 64 times the second's leaves
  S and T 9 of their bits (`sprite-first-q`).
- **Q is made positive.** Where a vertex's Q is negative, minus zero included, its S, T and Q are
  negated. A negative S or T is then cut to its 15 bits toward minus infinity, as two's
  complement cuts.
- **Across a triangle** each steps through the setup reciprocal of the doubled area, the
  gradient for a sixteenth of a pixel cut toward zero to 4 units of that fixed point. Between
  vertices each is held two bits finer than at one, to 17 bits from the exponent's first; a
  negative S is cut to those toward minus infinity too.
- **1/Q is a line from a table.** The top 16 bits of Q, counted from its own first, are used:
  the first is its mantissa's 1, the next 7 choose one of 128 lines, and the last 8 a place
  along it. A line is a start, 17 bits, and a fall across its 1/128, 8 bits, both in halves of
  the reciprocal's last place: the reciprocal is `(64 * start - fall * place - 1) >> 7`, 16
  bits (17 for a mantissa of exactly 1). The falls are the exact reciprocal's fall to the
  nearest half; the starts sit up to 2 halves above the exact reciprocal and up to 1 below, by
  no rule found, and a line doesn't start where the one before ends.
  [tables/gs-reciprocal-lines.csv](tables/gs-reciprocal-lines.csv) has the 128.
- **U is S times that, cut toward zero,** and V the same with T: the top 15 bits of S, counted
  from its own first, times the reciprocal, shifted down. A negative S goes in as its size and
  the sign is put back after.
- **The coordinate has 16 bits.** An S / Q of 2,048 texels or more, or of -2,048 or less, isn't
  wrapped into the texture: nearest reads texel 2,047 or -2,048, and bilinear filtering starts
  from 2,047 15/16 or -2,048 exactly, with no half texel taken off. Any S but zero over a Q of
  zero, or over one too small to keep a bit beside it, goes to the end its sign says; zero over
  zero is zero.

[tables/gs_texturing.py](tables/gs_texturing.py) is this section as a program, for a vertex's
values and for the division at a pixel, held to the console's answers.

*Held by* `stq-grid` and its six neighbours (16,384 pairs each: entries, lines, far, negative),
`st-q-ramps`, `texture-stq`, `bilinear-stq`, `sprite-first-q` and the two `-stq-signs` suites: every pixel of
all but `st-q-ramps-floats`, which differs in 2.

*Not known:* Q's gradient where it's steep; what a triangle whose Q changes sign draws; the end
of the range past mipmap level 0.

### Alpha blending

Each colour channel is

    ((A - B) * C >> 7) + D

where A, B and D are the source's channel, the destination's or zero, and C is the source's
alpha, the destination's or FIX. The shift rounds toward minus infinity, so a negative
difference stays negative. Then COLCLAMP clamps each channel to 0 to 255, or with it off, keeps
the low 8 bits. With PABE on, a source whose alpha is below 0x80 isn't blended. The destination
is read as 32 bits: a CT24 frame's alpha reads as 0x80, and a CT16 frame's channels as their 5
bits shifted up, its alpha as 0x80 or 0.

*Held by* `blending` (every choice of A, B, C and D, random FIX, COLCLAMP, PABE and FBA over
random backgrounds), `blend-fix`.

### The alpha and destination alpha tests

- The alpha test compares the alpha after texturing and fog.
- When it fails, AFAIL 0 writes nothing; 1, the frame but not Z; 2, Z but not the frame; and 3,
  the frame's colour but neither its alpha nor Z.
- The destination alpha test, unless the frame is CT24, compares the frame's alpha bit (bit 31,
  or a CT16 pixel's bit 15) with DATM, before the depth test, and fails to write anything.

*Held by* `alpha-tests`, `game-tests` and its two neighbours.

### Dithering

DIMX's entry for the pixel's position, (y mod 4, x mod 4), sign-extended from 3 bits, is added
to red, green and blue before COLCLAMP clamps or wraps them, and the result is then cut to 5
bits a channel.

*Held by* `dithering`, into a CT16 frame with random DIMX and COLCLAMP.

### Fog

With fog value F and the fog colour FOGCOL, each colour channel C becomes

    (F * C + (256 - F) * FOGCOL) >> 8

That is, FOGCOL weighs 256 - F, not 255 - F as the manual implies, and the sum is rounded down
once rather than each product on its own. Colour and fog are both whole numbers by then: none of
either's fraction goes into the blend. On a triangle F is stepped as a fifth colour channel
("Gouraud colour"), in blocks of 4.

*Held by* `fog`, and rows of flat fogged sprites.

### Lines

**Coverage.** A line draws one pixel at each whole position along its longer axis (y when the
two are equal): the pixel nearest the line there, halves rounding up. That pixel is drawn if the
line reaches that position, or starts inside the pixel's diamond, the points within half a pixel
of its sample point by |dx| + |dy|; but not if the line ends inside it, so strips join without
drawing a pixel twice. A point exactly on the diamond's edge is inside it on the near side
across the line's longer axis and outside on the far side: for a line longer across than
down, the two upper edges are inside and the two lower outside; for one longer down, the two
left-hand edges are inside and the two right-hand outside. All nine ends the kept suites put
on an edge where it decides go so (`experiments/2026-12-03/line-ends/edges.py`); the corners
on the longer axis itself, none of which they have, are taken as inside.

**Colour.** A Gouraud line is shaded by the triangles' rule ("Gouraud colour") along its longer
axis, from its first vertex: the gradient through a reciprocal of its length with 8 significant
bits, cut to 10 bits between blocks and 4 inside them. Along a row, blocks are 8 pixels anchored
at their third, from the first pixel the line draws down to an even one, and a line
drawn leftward is worked out as its mirror image. The first pixel drawn is the first vertex's
x up to a whole pixel, or the pixel before where the line starts inside that one's diamond
past its sample point (one line of `gouraud-lines`' 32 does, and was 91 of the suite's 93
misses). Down a column, blocks are pairs of rows
anchored at their first in the line's direction: the top row going down, the bottom one going up. The
anchor's product is cut toward zero to 10 bits as a triangle's is. Here too the rows count
from the pixel whose diamond the line starts in. A line exactly as long across as down is
coloured along its row, though it draws a pixel on each row as one longer down does
(`primitive-kinds`' strips).

Points cover the pixel their vertex rounds to.

*Held by* `lines`, `lines-2` (every line exactly), `gouraud-lines`, `steep-gouraud-lines`, `primitive-kinds` (every pixel).

*Not measured:* Z, fog and texture coordinates along a line.

### Mipmaps

**The level of detail** is, in sixteenths of a level,

    K - (16 << L) * (Q's exponent) - step

- **Only Q's exponent and the top 7 bits of its mantissa count.** All 128 values of a 15-bit Q
  in each 1/128 of the mantissa draw the same level.
- **The step is from a table, for the mantissa's 1/128 and L.** L of 3's steps are 128 log2 of
  the mantissa to the nearest whole number. L of 2's are half that, rounded up. L of 1's and L
  of 0's are near a quarter and an eighth of it, but aren't any rounding of it, nor of one finer
  value behind all four, and both dip by one at entry 115 of 128, between neighbours that agree.
  [tables/gs-level-of-detail-steps.csv](tables/gs-level-of-detail-steps.csv) has the 512.
- **K and the exponent enter exactly:** the same step at every K, and 2^L levels an octave.
- **The filters that read one level** (MMIN 2 and 4) round the level of detail to the nearest;
  those that read two (3 and 5) blend them by its low four bits, `(a * (16 - w) + b * w) >> 4`.

**A triangle works it out once for each 4 pixels by 2 rows,** the blocks its colour steps in,
from Q at one pixel of the block:

- **The column** is the block's second, or where the triangle doesn't draw that, the nearest to
  it that the triangle draws in either of the block's rows. So a row that starts in a block's
  third pixel takes Q there, and a block whose first pixel alone is drawn, at the end of a row,
  takes it at that pixel.
- **The row** is the upper one if the triangle draws that column there, and otherwise the
  lower. A triangle whose first row is an odd one takes that row's Q for it.

A sprite's level is its Q's throughout.

**Bilinear filtering of a level under 8 texels across** reads past the level's edge: see
"Bilinear filtering".

*Held by* `lod-grid` (two suites, 16,384 sprites each with a filter, L, K and Q of its own),
`lod-ramps`, `lod-ramps-down`, `lod-edges`, `lod-edges-down`, `q-ramps`, `marked-mipmaps`,
`marked-bilinear-mipmaps`: every pixel of each.

### Filters without mipmaps

With MXL of 0, the GS filters by MMAG at any level of detail, whatever MMIN says. A texture with
MMAG linear and MMIN nearest, as Katamari Damacy's floor is, is filtered linearly even where the
level of detail says it's minified.

*Held by* `game-filters`.

### Every setting games use, held to the console

Suites built from the games' census, a cell or a pair of buffers for each setting games use:
`game-primitives` (70 kinds and attribute sets), `game-tests` (31 pixel tests), `game-filters`
(21 filter settings), `game-textures` (26 formats, functions and palettes) and `game-buffers`
(30 frame and Z buffer setups), with later censuses' additions in suites of their own (`-2`,
`-3`). They found one rule of their own:

- **A 16-bit frame folds a 24- or 32-bit Z buffer.** Under a PSMCT16 frame, a PSMZ24 or PSMZ32
  buffer keeps its own block layout but is paged as the frame is, so a 64 by 64 page of pixels
  holds only 8KB of Z: pixel (x, y)'s Z goes where the usual layout keeps (x', y'), with x' = x
  with bit 5 taken from y, and y' = y with bit 4 taken from x's bit 5. Rows 16 apart, in the
  same column, share a Z, and nothing else does; every Z is written whole, and nothing lands
  outside the buffer's two pages. Since the two rows' depth tests and writes depend on each
  other, the order pixels are drawn in matters. A PSMCT16S frame doesn't do this. Gran Turismo 4
  draws so.

*Held by* `z-under-16-bit-frames` and its two neighbours, `game-buffers`.

### Texture formats and functions

Every format reads as the manual says: PSMCT32, 24, 16 and 16S, PSMT8, PSMT4, and PSMT8H,
PSMT4HL and PSMT4HH in the upper bits of 32-bit pixels, the paletted ones through 32- and 16-bit
palettes in CSM1's layout, with TEXA's alpha expansion. MODULATE, DECAL, HIGHLIGHT and
HIGHLIGHT2 are as the manual has them, with the texture's alpha and without.

*Held by* `texture-formats`, `texture-functions`, `game-textures`.

### Other modes

Each as the manual says, apart from what's above:

- **24-bit frames and Z buffers** (`frame-24`): drawing leaves the alpha bytes of a PSMCT24 frame
  and the top byte of a PSMZ24 buffer as they were.
- **Context 2** (`context-2`): every register of the second context, chosen by PRIM's CTXT.
- **REGION_CLAMP and REGION_REPEAT** (`region-clamp`, `region-repeat`).
- **Frame masks and scanline masks** (`frame-masks`): FBMSK with every SCANMSK.
- **Frames in PSMZ24 and PSMCT16S, and a PSMZ16S Z buffer** (`z-formats`).

### Antialiasing

AA1, PRIM's bit 7. The rules below are close and not complete: see "not known". Which pixels
make a triangle's fringe is as PCSX2's software renderer chooses them, read from its source on
2026-12-02 after it scored better than this page's rule had
([pcsx2-compared.md](pcsx2-compared.md)), and borne out on the console since.

- **Coverage is a distance across the minor axis, not an area.** A triangle's pixels whose
  centres are inside it cover 128. Each edge also has a fringe: at each place along the edge's
  major axis (x for an edge shallower than 45°, y otherwise), the one pixel whose centre is
  nearest outside it across the other axis. It covers 128 less 128 times that distance,
  rounded down, or what the edge's stepper makes of it where that's measured ("A triangle's
  fringe along a stepped edge", below).
- **Exactly on a centre.** A centre exactly on an edge that isn't a top or left one isn't the
  triangle's own pixel, and is that edge's fringe there, at full cover. Outside a top or left
  edge, the pixel a whole pixel away is the fringe, covering nothing, and is drawn all the
  same: with ABE and an alpha of its own it blends at full strength, so a level top edge
  through a row of centres draws the whole row above it.
- **Ends and corners.** An edge's run goes a pixel past each of its ends along its major
  axis, and a fringe pixel must pass the other two edges' own tests, the top-left rule
  included. That settles the corners: nothing is drawn beyond a corner along an edge's
  extension. Across, the fringe keeps within the whole pixels around the triangle's least and
  greatest x; down, within a pixel of its least and greatest y.
- **A line spreads across its minor axis.** For each column (or row) the line draws, the two
  pixels whose centres are within a pixel of the line across its minor axis are drawn, each
  covering 128 less 128 times its distance, rounded down and held to 127: a line through a
  centre covers 127 of that pixel, and nothing of the pixel a whole pixel above or to the
  right, which is drawn all the same.
- **Coverage stands in for alpha before the alpha test.** Without ABE the coverage is the
  pixel's alpha: tested by the alpha test, blended by as ALPHA says (its own A, B, C and D,
  the destination's alpha or FIX where C names them, COLCLAMP after), and written. With ALPHA
  left at (Cs − Cd)·As + Cd each pixel becomes (Cs − Cd)·coverage >> 7 + Cd. PS2SDK's cube
  draws under a test of alpha against 0, and a PS2 leaves alone the fringe pixels that cover
  nothing.
- **With ABE, coverage replaces an alpha of exactly 0x80 on the edges, and nothing else.** The
  fringe is drawn, and every pixel blends as ALPHA says with its own alpha and writes it, as
  without AA1; except that an edge's pixel whose alpha is 0x80, as an opaque texture's is,
  takes its coverage.
- **The fringe is tested against Z but doesn't write it.**
- **A line with AA1 writes no Z at all**, where a triangle's own pixels do.
- **Points and sprites ignore AA1.**

**A triangle's fringe along a stepped edge** (2026-12-02: flat AA1 triangles without ABE over a
cleared frame, where the alpha read back is the fringe's coverage; one edge the frame's height
or width at a time with the other two meeting far outside the scissor, 48 edges a run: steep
to the left and right, upright, 4,096 sixteenths high and other heights, shallow above and
below; then 192 whole triangles). The distance rule above gives 92% of a long steep edge's
fringe and 84% of a nearly upright one's. The console's coverage is what an edge stepper
leaves, and it steps each kind of edge its own way. First the two kinds stepped in blocks,
with nothing fitted to an edge: **a steep edge that is its triangle's tallest, and a shallow
edge that isn't.** Call the axis
the edge runs along its major axis and the other its minor one, positions in pixels with
centres at whole numbers, and u = 1/2^17 of a pixel:

- **The slope** s is minor over major, rounded to the nearest u, a half away from 0. An edge
  that moves a sixteenth of a pixel in 4,153 sixteenths of rows steps as though in 4,096.
- **The line** runs at slope s through the edge's *outermost vertex*: of its two, the one
  furthest out across the minor axis (the least x of a left edge, the greatest of a right one,
  the least y of a top edge, the greatest of a bottom one). The line through the other vertex,
  or through the upper one, fits edges that lean one way and not the other.
- **Pixels go in blocks of four columns and two rows.** Rows pair as an even row and the odd
  one under it. Columns group in fours from an even column by the outermost vertex: its own
  column or the next when it is the edge's left end, the next or the one after when it is the
  right end ((column + 1) & ~1, (column + 2) & ~1).
- **One pixel of a block sits on the line; the rest are reckoned from it.** Along the major
  axis the reference is the place nearer the outermost vertex: for a steep edge the row of the
  pair on that vertex's side, for a shallow edge the third column of the group counting from
  that vertex's side. Another place along the major axis takes the reference's minor
  coordinate plus its distance in pixels times a coarser slope: s rounded away from 0 to a
  whole 64 u (1/2^11 of a pixel). With a slope of 31 u a steep edge's coverage changes on odd
  rows only, 34 rows and then 32 apart.
- **Coverage has eleven bits before its seven.** With m the edge's minor coordinate there in
  units of 1/2^11, rounded toward the inside (up for a left or top edge, down for a right or
  bottom one), a left or top edge's fringe pixel p covers (2048·(p + 1) − m − e) >> 4 and a
  right or bottom edge's (m − 2048·(p − 1) − e) >> 4.
- **A pixel across is 2,047/2,048 of one.** e is how many pixels inward of the block's
  reference the pixel is across the minor axis: for a steep edge counted from the group's
  third column from the outermost vertex's side (−2 to 1), for a shallow edge 0 on the row of
  the pair nearer that vertex and 1 on the other.
- **Unless the edge's major extent is a power of two** in sixteenths: then e counts for
  nothing. Measured at 2,048, 4,096, 8,192 and 16,384 sixteenths against 3,072, 5,120, 6,144
  and 12,288, the latter with slopes the console holds exactly, so it's the height and not
  the slope's rounding that decides. It looks like a reciprocal's leftover.

Nothing fitted, that gives 100% of the fringe on 48 edges 4,096 high, 99.6% on upright ones,
98.8% and 99.1% on steep left and right ones, 99.2% across other heights, and 98.9% to 99.5%
on shallow ones; what's left grows with the slope, as a start a few u further inward would.
On whole triangles 64 pixels across, away from ends and corners, it gives 97% to 99% of those
two kinds of edge, where distance gives 95%.

**The other two kinds step their own ways.** On a steep edge that isn't the tallest, and a
shallow edge that is, the blocks' rule does worse than distance (93% against 97% and 95% on
whole triangles).

*A steep edge that isn't the tallest* (long ones asked about alone, the third vertex far to
the side and beyond one end: 48 with any slopes, 48 in triangles whose every slope the console
holds exactly, and one edge under a third vertex moved one way at a time):

- **The line is the edge's own where it crosses the opposite vertex's row,** which is off the
  edge's end, and runs from there at the stepped slope. The same edge under a third vertex
  100 to 587 rows above it sits further inward by the slope's rounding for each of those rows
  (0.92 u a row for a slope of −3,870.92 stepped as −3,870), to the unit.
- **The slope is dx/dy to a whole u, rounded by where the edge's outermost vertex is:** to
  the nearest when that vertex is the triangle's middle one, cut toward 0 when it's the one
  the tallest edge shares. 874.85 steps as 875 and −3,892.92 as −3,892 on edges below the
  middle vertex; −3,870.92 as −3,871 and 2,973.88 as 2,973 on edges above it.
- **Rows pair, an even row and the odd one under it, and the row on the line is the one
  nearer the middle vertex:** the even row on the edge below that vertex, the odd row on the
  edge above it. The other row is the slope rounded to a whole 64 u toward the inside from it.
- **Nothing is short across,** and coverage is as for the tallest edge without e: the x
  rounded inward to 1/2^11, then >> 4. The line sits 3 u or so inward.
- **A step across from the opposite vertex adds a little, by the edge's height alone:** 0.19 u
  a pixel for an edge 4,131 sixteenths high, 0.14 for 3,001, 0.045 for 5,003, under 0.01 for
  4,217 and 6,007, none for 4,096; the same for slopes of −122, 61 and −244 sixteenths over
  that height, and in a straight line from 300 pixels across to 1,000. No reciprocal of the
  height cut at one width gives those five. It's left out of the emulator: 57 u at 300
  pixels, where a step of coverage is 1,024.

Nothing fitted, that gives 100% of the edges with exact slopes (distance: 99.1%), 94.5% of the
48 others (distance: 78%), 93% of the moved-vertex set (distance: 50% to 65%), and on whole
triangles all but 1% of such edges' fringe away from the ends, where distance left 6% to 9%.
Right edges mirror left ones.

*A shallow edge that is the tallest* (24 top edges and 24 bottom ones the frame's width, the
third vertex level with the middle and far beyond the outer end): **one plain line, with no
blocks.** It runs through the edge's inner end (the lower end of a top edge, the upper of a
bottom one) at dy/dx cut toward 0 to a whole u, and the coverage is its y rounded inward to
1/2^11, then >> 4. Along such an edge the console's coverage falls under the exact one by the
slope's cut for each column from that end, and by nothing where the slope is whole. Nothing
fitted: 97% of both sets (distance: 83% and 87%). On whole triangles 64 pixels across no
choice of end or rounding tells itself from another (all near 95.7%), so which end it is
rests on the long edges alone, where the third vertex was always beyond the outer end.

Not measured this way yet: an edge's ends and the corners, lines, and Gouraud or textured
fringes. The probes and the fits are in `experiments/2026-12-02/aa1-edges`.

**A line's coverage, measured and not yet a rule** (frames of 512 flat AA1 lines without ABE
over a cleared frame, where the alpha written is each pixel's coverage):

- A line along a row's centre covers 127 of its pixels, not 128, and nothing of the rows beside
  it.
- A level line f sixteenths below a row's centre covers 127 − 8f of that row and 8f − 1 of the
  next, 126 between them. From f of 8 up, the first is one more on about half the lines, by the
  line and not by the pixel; neither its length nor where its ends fall says which.
- On lines at any slope the two pixels of a column come to 127 in 3,035 of 3,284 columns, 126 in
  152 and 128 in 97. "127 less the distance in 128ths, cut down" gives 6,310 of 6,572 pixels and
  "128 less it" 6,178; neither is the rule.

*Held by* `antialiased`, `antialiased-2`, `z-antialiased-2`, `antialiased-edges` and `antialiased-edges-2` (one long edge at a time, of each kind: 80 and 517 of their 6,000 or so fringe pixels each one off), `antialiased-whole` (edges and
lines through pixel centres, and the alpha test), `game-primitives`, and PS2SDK's cube as a
whole frame. Every cell `game-primitives` still differs in, 16 of 128, is an AA1 one (190
pixels, `gouraud/cells.py`): the fringe is all that's left of that suite. With ABE and an alpha of its own, where only which pixels are drawn shows, every
pixel of the first two but 4 matches; the coverage itself is right in most pixels and a step
off in the rest: 145 pixels of `antialiased`, 491 of `antialiased-2`, most of those in its
Gouraud and fogged triangles, and 694 of `antialiased-whole`.

*Not known:* the coverage to its last step. "128 times the cover, rounded down" is a step
high in some of a triangle's fringe pixels, and "65,535 times it, cut to 7 bits",
the other candidate tried, is right in more of one suite and fewer of another. Along edges through
centres the two differ everywhere, and neither fits: a triangle with every vertex on a whole
pixel shows 128 and 64 where the second says 127 and 63, and a right triangle along rows and
columns of centres doesn't. Upright lines through centres cover 128 under an alpha test where
level ones cover 127. Whether a line's pixels are tested against Z.

### FIX

PRIM's bit 10, which the manual calls fragment value control. On a Gouraud line it holds the
colour and alpha at the **first** vertex's for the whole line, where flat shading takes the
last's. Points and sprites draw the same with it, having nothing to step.

*Held by* `game-primitives`. *Not measured:* FIX on triangles, and whether it holds fog, Z and
texture coordinates too.

### Whole frames

`ps2emu --record-gs <file>@<frames>` records every GS register write a program makes, up to so
many FINISH writes, and `scripts/gs-frame` plays the recording on the PS2 and in the emulator,
after clearing all of VRAM, then compares all of VRAM. A recording from a saved state starts
with VRAM's contents and the drawing registers, so the PS2 starts where the emulator was; the
GS's CLUT buffer isn't restored. The PS2's answers stay in `build/gsframe`, since a game's hold
its VRAM, unless `--save` keeps them in `tests/hardware/results`, as for PS2SDK's draw samples
(`scripts/ps2sdk-samples`): `vu1`, textured cubes drawn through VU1; `cube`, flat-coloured with
AA1 set; and `teapot`, Gouraud-shaded and blended.

One thing they found isn't explained: in PS2SDK's `texture` sample, after a screen clear whose
sprites run off the right of the 2048-pixel window, a read back from local memory moves nothing,
though FINISH arrives.

### Z formats as textures, and formats that aren't

- **PSMZ32, PSMZ24, PSMZ16 and PSMZ16S read as textures** as PSMCT32, PSMCT24, PSMCT16 and
  PSMCT16S do, alpha expanded by TEXA, under DECAL and MODULATE. Gran Turismo 4 samples its
  PSMZ24 depth buffer so.
- **Format 0x09 is sampled as PSMCT24.** Final Fantasy X sends it.
- **A transfer in format 0x3F takes 32 bits of data a pixel and writes four.** Each pixel is
  placed as PSMT4's is, by its pages, blocks and columns, but what's written is the top byte
  of the 32-bit word that place is in: the pixel's low four bits, in both halves of the byte.
  The word's other 24 bits stay. Eight of PSMT4's pixels share a word, so the last of the
  eight sent is the one that shows, and a 64 by 16 transfer marks 128 words. Its blocks are
  in PSMT4's order, not the Z formats', though its number is past theirs. Ōkami sends it.
  What a read back in the format gives isn't measured.

*Held by* `odd-textures`, `format-3f-transfers`.

## Open

- **What a PS2 does with a colour stepped past 255, a depth past 32 bits or a Q to zero:**
  below nothing colour gives 0 (256 pixels); no kept suite reaches the other ends.
- **Whether colour's 8-bit reciprocal is the setup reciprocal's table entry cut short.**
  Gouraud triangles' colour is otherwise the console's in every kept suite.
- **What depth's 32-bit reciprocal's scatter goes by,** and where its table comes from. The
  rule under "Depth" leaves 3% of areas on the other side, each within a tenth of a last
  place of the turning point: one ramp of `z-step-ramps` (104 pixels) is among them. The
  whole-number slopes and the offsets were read off the console, a bucket at a time; no
  formula from the setup table's entries gives them (the entry squared, cut or rounded at
  any length, gets 132 of 162 slopes at best). The setup table's own under-or-over is the
  same unknown at a bucket's centre.
- **Where the starts of the 1/Q table's lines come from,** Q's gradient where it's steep, and
  a triangle whose Q changes sign ("S, T and Q"); whether REGION_REPEAT wraps bilinear's second
  texel at 8 too.
- **Where the level of detail's steps for L of 0 and 1 come from** ("Mipmaps").
- **Pixels of the kept suites not yet put down to a rule:** 1 of `depth` (a triangle of 14
  bits' area, far from its turning point) and 6 and 5 of the two `z-two-edge-ramps`, each a
  Z one too high, which the 32-bit reciprocal doesn't account for; 1 of `frame-24`; 33 words of `frame-teapot`; and 17 of `frame-cube`, which draws with AA1.
- **Z, fog and texture coordinates along lines.** Of a line's ends: the diamond's two corners
  on the line's longer axis, which no kept line starts or ends on and the emulator takes as
  inside; and the rows a steep line's colour counts from when it starts inside a diamond,
  which rests on one line of `steep-gouraud-lines`.
- **AA1's coverage to its last step.** Each of a triangle's four kinds of edge has a measured
  rule ("Antialiasing"). Open in them: the small step across from the opposite vertex on a
  steep edge that isn't the tallest, which end a shallow tallest edge's line starts from when
  the third vertex isn't beyond its outer end, and a few u at the blocks' start. Open beside
  them: the ends and corners, lines, edges exactly through pixel centres, and whether an AA1
  line's pixels are tested against Z.
- **Why a read back stops working after sprites drawn past the window's right edge.**
- **PAL's and 240p's timing,** untested.
- **A second console.** Every table and constant here is one GS's.
