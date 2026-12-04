# For emulator authors

The findings of these pages most likely to matter to someone else's emulator, each in a few
lines: what a PlayStation 2 does, what's commonly done instead, how much it shows, and how to
check it. The rules themselves are stated once, in full, in the page each links to; this is the
way in. [findings.md](findings.md) lists them all.

Four things to know first.

- **One console.** Everything was measured on a single SCPH-30001 (GS revision 0x15, BIOS
  v1.10; [the console](README.md#the-console)). A table or a constant may be that machine's
  and not every PS2's. Nothing has been checked on a second.
- **The console's answers are in the repository,** in `tests/hardware/results`, 299 suites of
  them, with the commands that asked for each. Every script below takes `--offline` to compare
  an emulator's replay with them, no console needed, and without it asks a PS2 running
  ps2link again. The file formats are in
  [tests/hardware/README.md](../../tests/hardware/README.md), plain enough to feed to another
  emulator.
- **"Reached twice"** marks a rule where a second, independent implementation gives the
  console's answer on the same suite ([pcsx2-compared.md](pcsx2-compared.md)): the answer
  isn't an artefact of this project's tools. The rules without the mark rest on these
  measurements alone. What was read of other work, for whether a finding is new, is in
  [what was looked for](README.md#what-was-looked-for-elsewhere).
- **Where a rule isn't complete, it says so.** Each page ends with an "Open" list, and
  [accuracy-status.md](../accuracy-status.md) gives, suite by suite, how much of the console's
  answer the rule reproduces.

## At a glance

| Finding | Shows as | Page |
|---|---|---|
| [1/Q from a table of 128 lines](#the-gs-doesnt-divide-by-q) | Texels off by one along perspective edges | [GS](gs-hardware.md#s-t-and-q) |
| [The level of detail from a table, once for 4 pixels by 2](#the-level-of-detail-is-a-table-read-in-blocks) | Mipmap boundaries a pixel or a level off | [GS](gs-hardware.md#mipmaps) |
| [Bilinear filtering across, cut, then down](#bilinear-filtering-is-two-cuts-not-one) | A step too high in two pixels of three | [GS](gs-hardware.md#bilinear-filtering) |
| [Small textures filter past their edge](#textures-under-8-texels-filter-past-their-edge) | A wrong column on 1-, 2- and 4-texel textures | [GS](gs-hardware.md#bilinear-filtering) |
| [Gouraud colour in blocks of 8 by 2](#colour-steps-in-blocks) | A fifth of a triangle's values off by one | [GS](gs-hardware.md#gouraud-colour) |
| [Depth in groups of 4, through a tangent-line reciprocal](#depth-and-the-setup-reciprocal) | Z off by one, which decides ties | [GS](gs-hardware.md#depth) |
| [A sprite's texels step from its first vertex](#a-sprite-lands-just-short-of-a-texel-boundary) | The texel before, at every boundary | [GS](gs-hardware.md#texture-coordinates-on-sprites) |
| [A line's ends by diamonds, its colour from the first pixel drawn](#lines) | An end pixel missing or extra; a line's colours two pixels along | [GS](gs-hardware.md#lines) |
| [Fog weighs FOGCOL by 256 − F](#fog) | Fogged colours off by one | [GS](gs-hardware.md#fog) |
| [Three rules of the Z buffer](#three-rules-of-the-z-buffer) | Missing or misplaced depth in real games | [GS](gs-hardware.md#depth) |
| [AA1 blends with coverage even without ABE](#antialiasing-as-far-as-its-known) | Edges missing or opaque | [GS](gs-hardware.md#antialiasing) |
| [The IPU's inverse DCT, to the bit](#the-ipus-inverse-dct) | Films a step off, and wrapping samples | [IPU](ipu-hardware.md#the-inverse-dct-and-samples-out-of-range) |
| [The IPU's colour conversion and its errors](#the-ipus-colour-conversion-and-its-errors) | Dark pixels off by up to 19; a film that hangs | [IPU](ipu-hardware.md#what-isnt) |
| [VU flags four cycles late, in cycles](#vu-flags-arrive-four-cycles-late-counted-in-cycles) | A wrong branch after a division | [VUs](vu-hardware.md#when-results-become-visible) |
| [The divider isn't truncated](#the-divider) | The last bit of half of all quotients | [VUs](vu-hardware.md#the-divider) |
| [The multiplier, and a sum that underflows](#the-multiplier-and-a-sum-that-underflows) | 1.0 × x a step under x | [EE](ee-hardware.md#floating-point) |
| [XGKICK reads its packet as it goes](#xgkick-reads-its-packet-as-it-goes) | A packet overwritten before it's sent | [VUs](vu-hardware.md#xgkicks-pace) |
| [A VIF writes a vector in two cycles, and not while the program loads](#a-vif-writes-a-vector-in-two-cycles-and-not-while-the-program-loads) | A program reading what its VIF hasn't written yet, or has | [VIF](vif-hardware.md#how-fast-the-vifs-go-against-the-programs-they-start) |
| [The EE's timing, by instruction](#the-ees-timing) | Games that race a counter | [EE](ee-hardware.md#how-long-its-work-takes) |
| [The DVD drive's read times](#the-dvd-drives-read-times) | Loading too fast for a game's own waits | [IOP](iop-hardware.md#reading-the-disc) |
| [The SPU2's envelope, key on and decoding](#the-spu2) | Notes that start or end a sample off | [SPU2](spu2-hardware.md) |

## The GS

All of it by `scripts/gs-probe`, which draws on the console and reads VRAM back: one primitive
to a 32 by 32 cell, or 16,384 small sprites with constants of their own. `scripts/gs-probe
--offline --only <suite>` replays a suite, and
[tables/gs_texturing.py](tables/gs_texturing.py) is S / Q, the level of detail and bilinear
filtering as under 300 lines of plain Python with the tables beside it, checked against 114,688 of
the console's sprites by `--check`.

### The GS doesn't divide by Q

It multiplies by a reciprocal read from a table: the top 16 bits of Q choose one of 128 lines
and a place along it, and the reciprocal has 16 bits. Before that, a primitive's S, T and Q
are put on one exponent, the largest's, and each cut to 15 bits from there, so a large S costs
Q its low bits. A sprite divides by its second vertex's Q alone, yet its first vertex's
counts toward that exponent: a stale, large Q left in RGBAQ costs the sprite's S and T their
low bits. The result is a 16-bit coordinate that stops at ±2,048 texels and doesn't wrap.

- **Instead:** a float division for each pixel.
- **Shows as** a texel either way along edges in perspective, and at texture seams.
- **Check:** `stq-grid` and its six neighbours, 16,384 pairs each, and `sprite-first-q`;
  every pixel matches. The
  128 lines are in [tables/gs-reciprocal-lines.csv](tables/gs-reciprocal-lines.csv).
- **Open:** where the lines' starts come from; they fit no rounding of the exact reciprocal.

### The level of detail is a table, read in blocks

Only Q's exponent and the top 7 bits of its mantissa count, through a table of steps for each
L, and a triangle works the level out once for each 4 pixels by 2 rows, from Q at one pixel
of the block. A sprite's is its Q's throughout.

- **Instead:** a logarithm for each pixel.
- **Shows as** mipmap boundaries that fall a pixel or two elsewhere, in steps of 4.
- **Check:** `lod-grid`, `lod-ramps`, `lod-edges`; every pixel.
  [tables/gs-level-of-detail-steps.csv](tables/gs-level-of-detail-steps.csv) has the 512
  steps.
- **Open:** the steps for L of 0 and 1 aren't any rounding of a logarithm.

### Bilinear filtering is two cuts, not one

Weights are 4 bits. Each channel is filtered across first and cut to a whole number, then
down and cut again: `top = (c00 * (16 - wu) + c10 * wu) >> 4`, the same for the bottom, then
`(top * (16 - wv) + bottom * wv) >> 4`. One shift by 8 at the end is a step too high in two
pixels of three.

- **Reached twice,** on `bilinear-random-texels`.
- **Beware** test patterns that vary one way in each channel, such as coordinate textures:
  both orders give the same numbers on those. `bilinear-random-texels` uses random colours.

### Textures under 8 texels filter past their edge

With REPEAT, the second texel of each pair wraps at 8 where the level is smaller than that. A
texture 1, 2 or 4 texels across, or a mipmap level that size, blends its last column with
whatever is next in memory, not with its first.

- **Check:** `small-texture-edges`, `marked-bilinear-mipmaps`.

### Colour steps in blocks

Gouraud colour isn't the plane through the vertices, rounded: a fifth of a random triangle's
values differ from that by one. Pixels go in blocks of 8 by 2 rows (4 by 2 when textured or
fogged), each anchored at its third pixel; the gradient goes through a reciprocal of the area
with 8 significant bits, and steps by 10 fraction bits between blocks and 4 inside them. The
anchor's two products, across and down from the vertex, are each cut to 10 bits before they're
added. Nothing holds the result to the vertices' range: a value stepped past a vertex's stays
there.

- **Instead:** an even step for each pixel.
- **Shows as** one step of colour, in bands 8 pixels wide on shallow gradients.
- **Check:** the ramp suites and `gouraud-triangles`; the rule gives every pixel of every
  kept suite since 2026-12-02. `scripts/gs-interpolation` scores any rule against them.
- **Open:** whether the 8-bit reciprocal is the setup reciprocal's table entry cut short.

### Depth, and the setup reciprocal

Z steps in groups of 4 on colour's layout, never more than one from the exact plane. Its
gradients, and a sprite's and a triangle's texture gradients, go through one reciprocal: the
tangent to 1/w at the centre of w's top 9 bits, short of 1/w by at most a part in 2^18.

- **Instead:** Z stepped in 64 bits.
- **Shows as** Z off by one, which matters where two surfaces tie.
- **Check:** the `z-` suites, `z-reciprocal-sweep`, `depth-ramps`.
  [tables/gs-setup-reciprocal.csv](tables/gs-setup-reciprocal.csv) has the table's 256
  entries' sides.
- **The 32-bit reciprocal isn't rounded.** It's the value just under 1/w or just over, by a
  line with a whole-number slope in each bucket and the bucket's own offset
  ([tables/gs-depth-reciprocal.csv](tables/gs-depth-reciprocal.csv), read off the console;
  gs-hardware.md, "Depth"). The rule gets 97% of 46,000 areas; rounding gets 89%.
- **Open:** the 3% left, a scatter of 0.04 of a last place about the rule, and where the
  table's slopes and offsets come from.

### A sprite lands just short of a texel boundary

U and V step from the sprite's first vertex, by a gradient that went through the setup
reciprocal and was cut to 15 bits. Unless the width is a power of two, a coordinate that would
land exactly on a texel boundary lands a hair before it. A sprite mapping a texture one texel
to a pixel shows the texel before at each one; PS2SDK's `bigtex` sample does.

- **Check:** `texture-sprites`, `long-sprites`, `unit-sprites`.

### Lines

A line draws the pixel nearest it at each whole position along its longer axis. An end's
pixel is drawn if the line starts inside its diamond, the points within half a pixel of its
sample point by |dx| + |dy|, and not if it ends inside it. On the diamond's edge, the far
side across the longer axis is outside: the lower two edges for a line longer across, the
right-hand two for one longer down. A Gouraud line's colour steps in blocks of 8 pixels, as
a triangle's does, counted from the first pixel it draws, which is the pixel before the
first it reaches where it starts inside that one's diamond. A line exactly as long across as
down is coloured along its row.

- **Instead:** Bresenham's line, or the diamond rule with the edges one fixed way.
- **Check:** `lines`, `lines-2`, `gouraud-lines`, `steep-gouraud-lines`, `primitive-kinds`;
  every pixel matches.
- **Open:** Z, fog and texture coordinates along a line.

### Fog

`(F * C + (256 - F) * FOGCOL) >> 8`: FOGCOL weighs 256 − F, where the manual implies 255 − F,
and the sum is rounded down once.

- **Reached twice,** on `flat-fog`.
- **Check:** `fog`.

### Three rules of the Z buffer

Each found because a game draws so.

- **With ZTE off, nothing writes Z,** even with ZBUF's mask clear. Final Fantasy X draws
  millions of primitives this way.
- **With the frame in a Z format, the Z buffer is laid out as a colour buffer:** always the
  other way from the frame. Gran Turismo 4 draws into PSMZ24 frames, and samples its depth
  buffer as a texture.
- **A PSMCT16 frame folds a 24- or 32-bit Z buffer:** rows 16 apart, in the same column,
  share a Z, so the order pixels are drawn in matters. A PSMCT16S frame doesn't. Gran Turismo
  4 again.
- **Reached twice** for the first two, on `depth-tests` and `z-formats`.
- **Check:** `depth-tests`, `z-formats`, `z-under-16-bit-frames`, `game-buffers`.

Smaller ones of the same kind: with MXL of 0 the GS filters by MMAG whatever MMIN says
(Katamari Damacy's floor), and texture format 0x09 samples as PSMCT24 (Final Fantasy X sends
it).

### Antialiasing, as far as it's known

AA1's coverage is a distance across the edge's minor axis, not an area. Each edge of a
triangle has a fringe: the one pixel nearest outside it at each place along its major axis,
a pixel past each end, where that pixel passes the other two edges' tests. Without ABE the
coverage is the pixel's alpha, before the alpha test: tested, blended by as ALPHA says, and
written. With ABE, coverage replaces an alpha of exactly 0x80 on the edges and nothing else,
and a fringe pixel that covers nothing still blends by its own alpha. The fringe is tested
against Z and doesn't write it; a line with AA1 writes no Z at all.

- **Where it came from:** which pixels are drawn is PCSX2's rule, read from its software
  renderer and written here afresh; it bears out on the console to within 4 pixels of two
  suites. How the fringe's coverage steps along each of a triangle's four kinds of edge is
  measured on this console and stated in the page.
- **Open, and it matters:** the coverage's last step, which neither emulator has, most of all
  along edges through pixel centres. The suites are within 1% and not exact.
- **Check:** `antialiased`, `antialiased-2`, `antialiased-whole`.

## The IPU

By `scripts/ipu-probe`, which sends commands and streams and reads the output back.

### The IPU's inverse DCT

It isn't the exact transform rounded, nor an integer transform in print. It's distributed
arithmetic: tables of sums of weights, rounded to 14 bits after they're summed, read a bit of
the inputs at a time; columns first, to 16 bits, then rows. A sample far out of range wraps
before it's clamped, so 1191 comes out as 167.

- **Shows as** a step either way in ordinary pictures, and garbage where a stream overflows.
- **Check:** the model reproduces every one of 4,949,568 of the console's samples
  (`experiments/models/ipu-idct-model.py`); the `idct-` suites isolate each pass.

### The IPU's colour conversion and its errors

- **CSC doesn't clamp luma at 16,** and cuts each product toward zero. Without both, one
  channel in three of random bytes is off, by up to 19.
- **A BDEC error in the third or fourth luma block leaves the IPU busy until it's reset.**
  Which errors do isn't only a matter of the block, and the emulator's rule there is a fit.
- **A non-intra block that runs past its 64th coefficient isn't an error.** Its place is
  counted in 7 bits: places 64 to 127 are dropped, and 128 on land in the block after, every
  later block of the macroblock moving one on. Gran Turismo 4 runs BDECs on through the
  padding after its menu films' pictures.
- **Channel 4 stops at a CALL or a RET,** having read the tag and sent nothing; and TADR
  stays at a CNT's tag until its data has gone, which a game that stops and restarts the
  chain around each picture depends on.
- **Check:** `scripts/ipu-probe --offline`; `bdec-error-busy`, `bdec-overflow`, `chains`,
  `chain-interludes`.

## The vector units

By `scripts/vu-probe`: small microprograms that store what they see.

### VU flags arrive four cycles late, counted in cycles

A flag test sees the MAC, status and clipping flags an instruction wrote from four cycles
after it. The count is of cycles, not of instruction pairs: after a pair that waits for a
division, a test sees the new flags at once if four cycles have gone. An emulator that keeps
a short history of flags by pair, or in a small ring by cycle, gets the case after a wait
wrong; this one did until 2026-12-01.

- **Check:** `flags-mac`, `flags-status`, `flags-clipping`, and `flags-after-wait`, 864
  rounds with a WAITQ or a second DIV between the flags and the test.
- **Reached twice,** the case after a wait included.

Beside it: a result can be read four cycles after the instruction that makes it, a reader
sooner stalls, and the stall is by field (ADD.x then a read of .y doesn't wait). `hazards` and
`hazards-more` have the table.

### The divider

DIV, SQRT and RSQRT aren't truncated as sums are. The result is the quotient cut
to 24 fraction bits or one more, and DIV differs from the truncated quotient in half of random
inputs. It depends on the mantissas alone, and the EE's FPU has the same divider, bit for
bit.

- **Check:** `values-div`, `values-sqrt`, `values-rsqrt`;
  `experiments/models/efu_ask.py` asks a console for any list of inputs.
- **Open:** the logic that picks which of the two. It's a radix-2 SRT in carry-save form,
  and its digit goes by the top six bits of each remainder word and by the digit before: a
  table of that shape fitted to a console's quotients gives 99.8% of others, and the same
  table steps the square root right 99.6% of the time (`experiments/2026-12-02/divider`).
  This emulator uses that table.

### The multiplier, and a sum that underflows

MUL, in the VUs and the EE's FPU alike, gives the exact product cut to 24 bits or one step
under it. Which depends on the order: with 1.0 first and anything second it's a step under
nearly always, and with 1.0 second it never is. Random pairs are a step under once in a
thousand. A sum that underflows has an exponent of 0 and keeps its normalised fraction, where
a product that underflows is a signed zero. And the FPU's MADD.S is ACC plus the product by
the ordinary add, not the manual's pseudo-code: an exponent of 255 in ACC is a number, a zero
product adds as zero, and only an overflowing product takes over.

- **Shows as** x no longer x after a multiply by one, and bits in a register that should
  read as zero.
- **Check:** `scripts/fpu-probe --set arithmetic`, 59,250 cases.
- **Open:** the multiplier's rule. A truncated Booth multiplier comes close
  (`experiments/models/fpu-mul-booth.py`), its rows are added in groups of three that lose
  carries where they meet (`fpu-mul-rows.py`); this emulator multiplies by the first, as a
  fit. In the VUs the second operand, whose bits decide the loss, is VF[ft], its broadcast
  lane, Q or I (`vu-probe`'s `mul-orders`).

### XGKICK reads its packet as it goes

PATH1 reads the kth quadword after the tag three cycles later for each, starting three after
the XGKICK, not all at once when the instruction runs. A program may write over what's been
sent already, and only that.

- **Check:** `xgkick-pace`.

### A VIF writes a vector in two cycles, and not while the program loads

An UNPACK goes on while the program its MSCAL started runs, so which of them gets to a cell
first is a matter of cycles. A code takes one, an UNPACK two, and each vector written two
more, read or filled, whatever its format: the words cost nothing of their own. A write waits
while the VU's program loads or stores, and lands in the first cycle it doesn't. The program
starts 4 cycles after its MSCAL is taken. The DMA brings 8 quadwords at a time: VIF0's next 8
come about 38 cycles after it takes the sixth, VIF1's 40 after the last 8 began.

- **Check:** `vif-timing-4` (and `vif-timing` to `-3`, whose loads in a row hold the writes).
  A console's own runs differ by a cycle or two, VIF1's most, so the suites don't match one
  another exactly either.

## The EE's timing

`scripts/ee-timing` times loops of one instruction with Count. Two instructions issue a
cycle; MULT's result takes 4, DIV about 37, the FPU's add and multiply 4, DIV.S and SQRT.S 7,
RSQRT.S 13; a load that hits takes 2, a miss about 37, an uncached load about 30.
[ee-hardware.md](ee-hardware.md#how-long-its-work-takes) has the tables, with mixed pairs and
branches.

- **Shows in** games that poll a counter or race the IOP, more than in any one instruction.

## The DVD drive's read times

Measured through CDVDMAN on a pressed disc (`scripts/iop-probe --only disc`, which keeps
hashes and times, never sector data). Any read takes at least 1.1 ms; the drive holds a window
of 64 sectors that moves 32 at a time; a read as long as the window misses every time, 57 ms
each; a seek takes 47 ms for 64 sectors and longer the farther it goes; the first read after
a stop takes 1.5 s.

- **Shows in** games whose loading code counts on the drive being slow.

## The SPU2

By `scripts/iop-probe --only spu`, 71 watches of registers and sound RAM. Key on and key off
take effect on the next even sample, and a voice keyed on fetches for six samples before it
plays; an exponential decrease rounds its step down, and each envelope phase waits a whole
period before its first step; the interpolation sums its four products before shifting. The
Gaussian table entry by entry is still open.

## Checking any of this

Without a console, in this repository:

```sh
scripts/gs-probe --offline --only stq-grid       # one suite against the kept answers
scripts/accuracy-status                           # every suite, into docs/accuracy-status.md
python3 docs/hardware/tables/gs_texturing.py --check
```

With a PS2 running ps2link, the same scripts without `--offline` ask it again, and
`scripts/console-id` says which console answered. A second console's answers would be worth
more than anything else here: every table above is one machine's until then.
