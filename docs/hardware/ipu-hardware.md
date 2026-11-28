# The IPU

What a PlayStation 2's IPU gives for each command, measured by feeding it bitstreams made to
order and reading back everything it says: IPU_CMD, IPU_CTRL and IPU_BP after each command, and
every quadword it sends. It's written for anyone writing an MPEG decoder for the PS2, or an
emulator, who needs more than the EE User's Manual says, and it's the one place this project
keeps what it knows about the IPU: [discoveries.md](../discoveries.md) only tells the story of the
surprises, and links here. Its DMA channels' chains are in [vif-hardware.md](vif-hardware.md#chains)
too.

Each fact says how it's known:

- **Measured:** on a console, by `scripts/ipu-probe`. Everything from
  [what's the same as the manual says](#whats-the-same-as-the-manual-says) on is measured.
- **Manual:** stated in the EE User's Manual.
- **ps2tek:** stated in [ps2tek](https://psi-rockin.github.io/ps2tek/).
- **Observed:** in what software does on the emulator, or in other decoders' tables.

Everything here was measured on one console, a networked PS2 running ps2link. The data is in
`tests/hardware/results`, as `ipu-*.in.gz` and `ipu-*.out.gz`, and `scripts/ipu-probe` repeats
every measurement; `--offline` compares the emulator with the saved answers.

## How it's measured

1. **Commands.** `scripts/ipu-probe` writes a list of commands to `probe.in`: reset the IPU, set
   IPU_CTRL, feed a bitstream, and run a command, saying how many quadwords it should send. The
   bitstreams are coded exactly as the IPU reads them, with the tables in
   `src/ipu/ipu_tables.cpp`, so a wrong code there shows up as the console decoding something
   else: random macroblocks for BDEC under every setting that changes decoding (never one that
   starts with 8 zeros, which would make the one before it look for a start code), single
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

## The manual, the tables and real software

What the manual and other decoders settle, before any measuring:

- **BDEC reads the coded block pattern from the stream,** since IPU_CTRL's CBP is read-only.
  *Manual.*
- **Every command interrupts as it ends, and TOP reports busy during one.** *Manual.*
- **RGB16's alpha bit marks translucent pixels** (`A8 == 0x40`), not opaque ones. *Manual.*
- **The manual lists VDEC's codes with their exact results,** so its tables can be generated
  from its text. Its motion code table repeats `00000011001`; the second copy is a slip.
  *Manual.* MPEG-2's coefficient tables it leaves to the standard.
- **IPU_CMD shows the top of the stream before the first command, and a reset interrupts if a
  command is running.** *ps2tek.*
- **The tables are the standard's.** *Observed:* FFmpeg's `mpeg12data.c`, `mathtables.c`,
  `idctdsp.c` and `mpegvideodata.c` agree with every table the emulator has: B-14, B-15, the DC
  sizes, coded block patterns, both scans and the non-linear scale.
- **PS2SDK's `libmpeg` plays a stream through VDEC, BDEC, CSC and DMA unchanged,** I and P
  pictures alike, matching an encoder's reconstruction (`scripts/make_test_mpeg.py`). It shows a
  picture only when the next arrives, so a stream's last picture never appears, and it copies
  blocks for motion compensation through DMA channel 9, into the scratchpad. *Observed.* B
  pictures haven't run.

*In the emulator,* a command runs to completion when its data is there, and otherwise stays busy
and resumes as it arrives, drawing bits from its input only as it needs them, so channel 4
stalls when the FIFO is full. A macroblock's length isn't known in advance, so BDEC decodes from
a copy of the read position, starts again with more data if it runs out, and commits its bits
and DC predictors only once it has decoded whole.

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
quadwords, and one in luma sends nothing. The program has to see ECD, since the output it waits
for never comes. IPU_CMD reads 0x00010000 after an error, as the emulator gives it.

After an error in the first or second luma block, IPU_CTRL shows the IPU idle about 510 cycles
after the command was written. **After one in the third or fourth, it stays busy until the IPU is
reset** (`bdec-error-busy`, timing IPU_CTRL with Count up to 2 million cycles): with channel 3
taking output or not, and after a BCLR or a VDEC, which leaves it busy with ECD set; a reset
clears it, and a BCLR after that is done in 28 cycles. Which errors do this isn't only a matter
of the block: replaying Gran Turismo 4's own commands and stream on a console, an error in block
1, with block 0 not coded, left the IPU busy for good too. The emulator doesn't model it, as
modelled by block, GT4 stalls waiting for the IPU (below).

### A block whose coefficients run past the 64th

A non-intra block whose runs take it past its 64th coefficient isn't an error: a PS2 reads on to
the block's end, or to a code no table has, and the macroblock decodes, dropping what's past the
end (`bdec-overflow`: blocks one, two, eleven and sixty-five past, each ending properly, decode
without ECD, and as the coefficients within the block alone give, but for two samples off by one
in four of them, perhaps the mismatch control counting what was dropped, and a block 65 past,
where a PS2 puts something in the next block, by no rule found). The emulator had called it an
error, and stopped there. Gran Turismo 4 runs BDECs on through the padding after its menu films'
pictures, where it matters: there a PS2 reads 109 bits further before it meets its error.

### CBP clears as a command starts

IPU_CTRL's CBP, which BDEC and IDEC set, reads 0 again once any other command starts: replaying
Gran Turismo 4's commands on a console, its FDECs and VDECs after a BDEC show 0 there, where the
emulator had kept the BDEC's until the next.

### A DC value out of range wraps at 12 bits

An intra DC value, the predictor plus the difference, wraps as a 12-bit signed number before it's
scaled by the precision, and then saturates as a coefficient does. A difference of +2047 from the
reset predictor gives −128 everywhere at 11-bit precision and −256 at 10-bit precision. A
well-formed stream never gets there.

### The alternate scan weighs coefficients by their place in the block

A coefficient's weight is the matrix's entry for its place in the block, the matrix being loaded
in zigzag order, as the standard has it, whatever scan the coefficients come in. With the zigzag
scan that's the same as the entry for its place in the scan, which the emulator had used for
both; with the alternate scan it isn't, and the emulator's alternate-scan blocks were wrong
wherever the weights weren't flat. Now picture 3 of `scripts/make_test_mpeg.py`'s stream, which
uses the alternate scan, decodes through PS2SDK's `libmpeg` exactly as the encoder made it.

### The inverse DCT, and samples out of range

The inverse DCT gives every one of 192 single coefficients, at every position and three sizes,
exactly as the exact transform does, rounded to nearest. Its result then wraps at 10 bits, signed,
before it's held to −256..255, so a sample far past 255 can come out as −256, or anywhere: 1191
gives 167. Random macroblocks now match a PS2's in 98% to 99.9% of samples.

Fitted again on 2026-11-27, against every sample of the BDEC suites set beside the coefficients
that made it (`experiments/models/ipu-blocks.py`), three things about the transform are known:

- **The columns go first, and what they give is held in 16 bits.** The first pass's results are
  kept at √2 times the plain transform's scale, so that a DC coefficient comes to half itself,
  with 4 bits of fraction, rounded to nearest; a value past ±2048 stays at the limit. Every row of
  samples that was far out, 952 of them, had a first-pass value past 2048/√2 in the plain
  transform's terms, and no row that matched had one past 1350 (`ipu-saturation.py`): held so,
  5,663 samples far from the exact transform become 8. The fraction is 4 bits and no other by
  blocks whose coefficients are all in the first column, where the second pass only divides by 4
  (`ipu-isolate.py`).
- **The rows' result rounds halves up.**
- **The sums aren't exact.** With those rules and exact sums, 1,694 samples of 300,096 still
  differ, each by 1, at a value within 0.06 of a half. Solving for the first pass's results in
  blocks of one or two columns (`ipu-solve.py`) puts some a few sixteenths from the exact sum, as
  constants cut to about 13 bits would. Which constants, and where products are cut, the kept
  suites can't say: they have 62 blocks that exercise one pass alone. The `idct-` suites do
  nothing else, and wait for a console.

`experiments/2026-11-27/ipu-idct-two-rules.diff` is the first two in the emulator.

### A macroblock with no blocks coded

The `bdec-empty` suite decodes non-intra macroblocks whose coded block pattern is 0, as Gran
Turismo 4 sends, each starting a stream: in a real one VDEC reads a header before each, and a
coded macroblock followed straight away by the pattern's eight zeros makes BDEC look for a
start code instead. In MPEG-2, with Gran Turismo 4's settings or plainer ones, DC reset or not,
field DCT or not, every one matches: 9 bits read, a CBP of 0, nothing coded.

- **MPEG-1 has no code for a pattern of 0, and a PS2 takes it as an error:** ECD set, no bits
  read, a CBP of 0, and BDEC not finishing. The emulator had decoded it as an empty macroblock;
  now it gives the error.

### IDEC

The `idec` suite decodes slices of intra macroblocks with IDEC, straight to pixels, as Gran
Turismo 4 does (RGB32, the nonlinear quantiser, intra VLC table 1, DC precision 2), and with
each of IDEC's own options. A PS2 reads the slice as the manual has it, and as the emulator
did: the first macroblock without an address increment, each after with a 1, a type of 1, or
01 with a new quantiser, the DCT type when DTD asks, and an increment of 0 an error that ends
the slice where the emulator ends it. RGB16, dithering and the signed offset come out as CSC's.

- **After IDEC, IPU_CTRL's CBP is 0x3F,** every block coded, as after an intra BDEC; the
  emulator had left it 0.
- **A few pixels differ,** in 10 of 10 slices: most by 1 or 2, some by more, gathered in a
  macroblock or two of a slice. That's the inverse DCT's last samples, as in the BDEC suites,
  which differ in about as many macroblocks; it isn't shown pixel by pixel.

SETVQ, which every game sends a few times, only loads the colours PACK's 4-bit output uses, and
no game measured uses PACK, so it's left unprobed.

### Channel 4 in chain mode, and resuming it

The `chains` suite feeds the IPU a DMA chain on channel 4, as Okami and Gran Turismo 4 do, and
reads the stream back with FDEC, 32 bits at a time, so the order the data came in shows. CNT,
NEXT over data, an empty NEXT, REF and REFE all deliver as the manual says.

- **Stopped and started again partway through a tag, the channel goes on to the next tag,**
  even with CHCR written as 0x105 or 0x104, its TAG field 0, which as a tag would be REFE and
  end it. So a PS2 keeps what the last tag said, and doesn't take it back from CHCR. The
  emulator had read the end from CHCR, and stopped there; it now keeps it. The direction bit
  makes no difference.
- **A CALL delivers nothing:** with a CALL as the chain's first tag, nothing reaches the IPU,
  and the first FDEC waits for ever. The manual has CALL and RET only on VIF0, VIF1 and the
  GIF, which have an address stack. The emulator follows the CALL; what the channel's registers
  hold after isn't measured, so it's left so. No game measured sends one there.
- How much the chain has fed when a command runs isn't known to the probe, so the stream's
  position isn't compared for these, only what FDEC shows.

## Open

- **The last few samples.** Since 2026-11-27 the large differences are explained, by the first
  pass's 16 bits ("The inverse DCT", above), and what's left is the sums' own precision, for the
  `idct-` suites to settle. As it stood before: the rest differ by 1 at halves, which a PS2's
  fixed-point transform rounds differently, or where large coefficients overflow inside the
  transform: the `-big`
  suites, whose levels and weights no real stream has, match 94% to 98%. Counted sample by
  sample (2026-11-15), the BDEC and IDEC suites differ in 1,492 samples by exactly 1, either way
  and at either sign, and in 5,901 by more, many by ±511, all far out of range. What doesn't
  explain it: the MPEG reference decoder's integer transform (Chen–Wang, whose 10-bit clip table
  looked like the PS2's wrap) or libmpeg2's, both worse than the exact transform and both
  breaking `bdec-range`; and the exact transform's row results held in fixed point, 0 to 4
  fraction bits and 12 to 22 bits wide, wrapped or saturated, none of which helps, and whose
  width changes nothing, so nothing overflows between the passes.

  Blocks of two coefficients (`bdec-pairs`, a large DC and one more coefficient at chosen
  places; `bdec-pairs-random`, two at random places and sizes) narrow it. Out of range, two
  coefficients wrap exactly as the emulator has it: every one of 23,296 samples matches but 195,
  and those are off by exactly 1, each with an exact value within 0.021 of a half, either way.
  So the large differences need more coefficients than two, and the small ones are the
  transform's precision deciding near-halves. Separable fixed-point transforms (cosines at 10 to
  16 bits, 0 to 8 fraction bits between the passes, rows or columns first, every rounding) do no
  better than the exact one; summing each coefficient's contribution rounded to 7 fraction bits,
  as distributed arithmetic would, gets 160 wrong rather than 195, closer but not it.
- **Which BDEC errors leave the IPU busy until a reset,** and why: errors in the third and fourth
  luma blocks of a fully coded macroblock do, and one in block 1 with block 0 not coded does too,
  but one in block 1 of a fully coded macroblock doesn't. Not modelled, as Gran Turismo 4 then
  stalls in the emulator: between 120 and 135 s of its recipe it meets BDEC errors in its menu
  films (9 of them, down from 162 once a block past its 64th coefficient wasn't one), and waits
  for the IPU to go idle. Its own commands, replayed on a console, leave the console's IPU stuck
  too, at an earlier one of them, so the real game must recover in a way the emulator's run
  doesn't reach, perhaps by resetting the IPU.
- **A block 65 coefficients past its end,** where a PS2 writes into the next block, and the two
  samples off by one when coefficients past the end are dropped.
- **Why** IPU_CMD reads 0x00010000 after an error.
