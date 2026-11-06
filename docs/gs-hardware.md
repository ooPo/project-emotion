# The GS, measured on hardware

What a real PlayStation 2's Graphics Synthesizer does when it draws, measured by drawing
primitives on a console and reading VRAM back. It's written for anyone writing homebrew or an
emulator who needs to know what the GS really does where the GS User's Manual stops: which pixels
a primitive covers, and what values it gives them.

Everything here was measured on one console, a networked PS2 running ps2link, unless it says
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

### Talking to ps2link

ps2link takes commands, and sends console output, as UDP on port `0x4712`, and serves `host:`
files over a TCP connection the host makes to port `0x4711`. Each message starts with a
big-endian command word and a 16-bit length. The console output comes from a different source
port than the one commands go to, and a ps2client that waits for an answer from the port it sent
to concludes that ps2link "accepted the connection but does not answer". `scripts/ps2link`
speaks the protocol directly, and serves `host:` from a folder. A reset command
(`0xBABE0201`) first ends a probe still running from before.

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
nine of 36,164 by two. It's sometimes higher and sometimes lower, and
the difference reaches a whole step even where the exact value is nowhere near a whole number.

What it does is still being worked out. What's known:

- **It doesn't depend on the vertices' order.** The same triangle sent in all six orders gave
  the same pixels, in 16 triangles of 16.
- **It doesn't depend on where the triangle is,** at least when moved by multiples of 32 pixels:
  32 moved copies of 32 matched.
- **It isn't a straight line along a row.** On long ramps, whose colour changes only from left
  to right, no single line passes through every pixel's value once a row is longer than a few
  dozen pixels.
- **It isn't a gradient in fixed point,** stepped from a vertex. Gradients of 4 to 16 fractional
  bits, rounded down or toward zero, with products rounded to 0 to 8 bits, from any vertex or
  the top one, match at best 90% of samples.

### Depth

Z interpolated across random triangles into a PSMZ32 buffer, with ranges from 4 to 32 bits,
differs from the exact plane rounded down by one in 3.6% of pixels, and never by more.

## Still to measure

- Gouraud colour's rule, and Z's.
- Texture coordinates: S, T and Q with perspective division, and U and V; filtering, and
  which texels bilinear filtering reads with what weights; levels of detail.
- Lines and points, fog, alpha blending, the alpha and destination alpha tests, dithering, and
  the 16 and 24 bit formats.
