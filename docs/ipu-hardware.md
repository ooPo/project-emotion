# The IPU, measured on hardware

What a real PlayStation 2's IPU gives for each command, measured by feeding it bitstreams made to
order and reading back everything it says: IPU_CMD, IPU_CTRL and IPU_BP after each command, and
every quadword it sends. It's written for anyone writing an MPEG decoder for the PS2, or an
emulator, who needs more than the EE User's Manual says.

Everything here was measured on one console, a networked PS2 running ps2link. The data is in
`tests/hardware/results`, as `ipu-*.in.gz` and `ipu-*.out.gz`, and `scripts/ipu-probe` repeats
every measurement; `--offline` compares the emulator with the saved answers.

## How it's measured

1. **Commands.** `scripts/ipu-probe` writes a list of commands to `probe.in`: reset the IPU, set
   IPU_CTRL, feed a bitstream, and run a command, saying how many quadwords it should send. The
   bitstreams are coded exactly as the IPU reads them, with the tables in
   `src/ipu/ipu_tables.cpp`, so a wrong code there shows up as the console decoding something
   else: random macroblocks for BDEC under every setting that changes decoding, single
   macroblocks at the edges of the format, random codes from every VDEC table, random bytes for
   FDEC, and random macroblocks of bytes for CSC.
2. **The console.** `tests/hardware/ipu_probe.c` runs the list. It feeds each bitstream through
   DMA channel 4 in normal mode, starts channel 3 for the command's output, writes IPU_CMD, and
   waits for the IPU to go idle and channel 3 to end, or gives up after a while. It writes what
   it saw to `host:probe.out`, with how far channel 4 has got. The bitstreams come from a file,
   through the data cache, so it flushes the cache before feeding them; without that, a suite's
   first tests read whatever memory held before.
3. **The emulator.** The same program runs in the emulator after its BIOS, with `--host` serving
   the same files, and the script compares the two command by command. It leaves out how full
   the FIFOs are, which depends on how fast DMA keeps up, unless asked with `--strict`.

## What's the same as the manual says

- **VDEC** decodes every code of every table, for every picture type, in MPEG-1 and MPEG-2,
  exactly as the manual's tables give them, and a code only MPEG-1 has is an error in MPEG-2.
- **DC differences** of every size decode as the standard says at every precision, and
  non-intra coefficients saturate at ±2047 and samples at −256 and 255, rounded to nearest.
- **CSC's weights** are the manual's: 0x95 for luma, 0xCC, 0x68, 0x32 and 0x102 for chroma, in
  sevenths of a bit, each product keeping one fraction bit before the sum is rounded. RGB16 and
  its dithering follow from RGB32 as the manual describes.
- **The thresholds** go by the largest channel: below TH0 a pixel is black with an alpha of 0,
  below TH1 its alpha is 0x40, and otherwise 0x80.
- **The stream's position**, as a program works it out from IPU_CTRL and IPU_BP (the quadwords
  DMA has fed, less IFC and FP, in bits, plus BP), agrees after every command. The FIFOs fill
  differently: a PS2's channel 4 feeds 8 quadwords at a time, and it holds one in FP sooner.

## What isn't

### Luma below 16 darkens, and products are cut toward zero

CSC doesn't clamp luma at 16: Y − 16 goes negative, and makes the colour darker still. Each
product's dropped bits are cut toward zero, not toward minus infinity, so a negative product
loses less. With both, every pixel of every test matches; without them, about one channel in
three of random bytes was off by up to 19.

### A skip can fall 32 bits short

The FB field of every command skips bits before it starts, but only within the 64 bits from the
32-bit word the stream is in. When the stream's position within its word, plus the skip, is 64
or more, it takes 32 bits fewer. Every one of 64 FDEC skips of 0 to 63, one after another, fits
that rule, and none fits a plain skip. Only skips of 33 or more can hit it.

### What follows a macroblock decides a start code, or an error

After a macroblock, a BDEC that sees at least 8 zero bits starts looking for a start code: it
moves to the next byte, past any zero bytes ahead of one, and flags SCD in IPU_CTRL if 0x000001 is
there, stopping at it. If anything else is, it flags ECD, an error, and stops at the byte where
that is. Fewer than 8 zeros, or ones, flag neither. If the zeros never end, it waits for more
data, busy, and a program that ends a stream without a start code waits forever. The macroblock
itself has been sent by then.

Afterwards, IPU_CMD shows the next 32 bits of the stream, as FDEC would.

### An error sends what was decoded before it, by plane

A code no table has, a forbidden escape level of 0, or an MPEG-1 DC size past 8 stops the
command with ECD, before the code. The IPU sends the luma once all four of its blocks are decoded,
and the chroma after both of its blocks, so an error in chroma still sends the luma's 32
quadwords, and one in luma sends nothing. It isn't busy afterwards; the program has to see ECD,
since the output it waits for never comes.

### A DC value out of range wraps at 12 bits

An intra DC value, the predictor plus the difference, wraps as a 12-bit signed number before it's
scaled by the precision, and then saturates as a coefficient does. A difference of +2047 from the
reset predictor gives −128 everywhere at 11-bit precision and −256 at 10-bit precision. A
well-formed stream never gets there.

## Still unexplained

- **The inverse DCT.** Random macroblocks with large coefficients give samples of −256 where the
  emulator, saturating, gives 255, and small differences of up to 3 elsewhere. A single
  coefficient that pushes part of a block past 255 does it too, so the inverse DCT's own
  arithmetic overflows somewhere inside. `bdec-range` has the impulse response of every position
  at three sizes, which should pin down its precision.
- **MPEG-1's reconstruction** differs by 1 here and there, in intra and non-intra blocks.
- **Busy after an error in blocks 2 and 3.** After an error in the third or fourth luma block,
  IPU_CTRL shows the IPU busy, unlike an error in any other block.
- **IPU_CMD after an error** reads 0x00010000.
