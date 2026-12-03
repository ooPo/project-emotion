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

Everything here was measured on one console, a SCPH-30001 ([which one, exactly](README.md#the-console)), a networked PS2 running ps2link. The data is in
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
for never comes. IPU_CMD reads 0x00010000 after an error. "Before the code" holds for the
forbidden escape too: the stream is left at the escape's first bit, not after its 24, where
the emulator had left it until 2026-12-02 (`bdec-edges`).

After an error in the first or second luma block, IPU_CTRL shows the IPU idle about 510 cycles
after the command was written. **After one in the third or fourth, it stays busy until the IPU is
reset** (`bdec-error-busy`, timing IPU_CTRL with Count up to 2 million cycles): with channel 3
taking output or not, and after a BCLR or a VDEC, which leaves it busy with ECD set; a reset
clears it, and a BCLR after that is done in 28 cycles. Which errors do this isn't only a matter
of the block: replaying Gran Turismo 4's own commands and stream on a console, an error in block
1, with block 0 not coded, left the IPU busy for good too.

### A block whose coefficients run past the 64th

A non-intra block whose runs take it past its 64th coefficient isn't an error: a PS2 reads on to
the block's end, or to a code no table has, and the macroblock decodes, dropping what's past the
end (`bdec-overflow`: blocks one, two, eleven and sixty-five past, each ending properly, decode
without ECD, and as the coefficients within the block alone give). Gran Turismo 4 runs BDECs on through the padding after its menu films'
pictures, where it matters: there a PS2 reads 109 bits further before it meets its error.

**The place is counted in 7 bits, and its carry is the next block**
(`experiments/2026-12-02/ipu-past/past.py`, 2026-12-02, 30 cases). Places 64 to 127 from the
block's start are dropped; place 128 is the first coefficient of the block after, 129 its
second, and so on, with 192 to 255 dropped in turn and 256 the first of the block after that.
The block run into needn't be coded: it's written all the same. And every later block of the
macroblock moves one place on for each time this happened: with blocks 0 and 2 coded and
block 0 running on, block 1 holds what ran on and block 2's own coefficients come out as
block 3. A luma block moved to the fifth place comes out as Cb; one moved past the sixth is
lost, as is what the sixth runs on into. CBP in IPU_CTRL shows the pattern as coded.

**Run on twice in one macroblock, and the IPU never finishes.** The samples are sent, IPU_CTRL
shows what it would have, and it stays busy, whether one block ran on twice or two blocks once
each. What it is doing then, and what more data would do, isn't measured; the emulator sends
the macroblock and waits likewise.

### CBP clears as a command starts

IPU_CTRL's CBP, which BDEC and IDEC set, reads 0 again once any other command starts: replaying
Gran Turismo 4's commands on a console, its FDECs and VDECs after a BDEC show 0 there.

### A DC value out of range wraps at 12 bits

An intra DC value, the predictor plus the difference, wraps as a 12-bit signed number before it's
scaled by the precision, and then saturates as a coefficient does. A difference of +2047 from the
reset predictor gives −128 everywhere at 11-bit precision and −256 at 10-bit precision. A
well-formed stream never gets there.

### The alternate scan weighs coefficients by their place in the block

A coefficient's weight is the matrix's entry for its place in the block, the matrix being loaded
in zigzag order, as the standard has it, whatever scan the coefficients come in. With the zigzag
scan that's the same as the entry for its place in the scan; with the alternate scan it isn't. Now picture 3 of `scripts/make_test_mpeg.py`'s stream, which
uses the alternate scan, decodes through PS2SDK's `libmpeg` exactly as the encoder made it.

### The inverse DCT, and samples out of range

The IPU's inverse DCT isn't the exact transform rounded, nor any integer transform in print. It's
distributed arithmetic: no multiplier, only small tables of sums of the weights, read a bit of
the inputs at a time. As modelled it gives the sample a console gives for every one of 4,949,568
(`experiments/models/ipu-idct-model.py`), the suites of random macroblocks among them.

**A pass** turns eight inputs into eight outputs, and both passes are the same circuit:

- An input u's weight in output x is cos((2x + 1)uπ/16)/√2, and 1/2 for input 0: the plain
  transform's weight times √2, so a DC coefficient comes out of a pass halved.
- For each output x of 0 to 3 there are two tables of 16 words, one for the even inputs (0, 2, 4,
  6) and one for the odd (1, 3, 5, 7). The entry for a set of inputs is the sum of their weights,
  rounded to 14 fraction bits *after* it's summed. So inputs 2 and 6 together, in output 0, are
  weighed by 15137/16384 where each alone has 10703 and 4433, which sum to 15136. The odd tables
  of outputs 1 and 3 hold their sums negated.
- A table's sum is made a bit of the inputs at a time, the inputs as 16-bit two's complement
  numbers: for each bit, the entry for the inputs that have it set is added at that bit's weight,
  and the sign bits' entry is taken away.
- The even sum E and the odd sum O are each cut to 6 fraction bits, toward minus infinity.
  Outputs x and 7 − x are E + O and E − O, the other way round for outputs 1 and 3, whose O
  is the negated one. Because each is cut before they meet, E − O isn't the cut of the true
  difference.

**The columns go first.** Their result is rounded, halves up, to 4 fraction bits. It has 17 bits
there, which a value past them wraps in, and is then held to 16: a value past ±2048 stays at the
limit, and one past ±4096 comes back with the other sign first. Every row of samples that had
been far from the exact transform's is one where a column's result passes 2048.

**The rows follow**, on those 16-bit values, and their result is halved and rounded, halves up, to
a whole number. That wraps at 10 bits, signed, before it's held to −256..255, so a sample far
past 255 can come out as −256, or anywhere: 1191 gives 167.

How it was found, as the earlier searches all failed: the far samples came a row at a time, which
gave the order of the passes and the 16 bits between them; blocks with coefficients in the top
row alone, which the first pass only halves, gave the second pass by itself, one input at a time
(`idct-row-singles`: every weight is its cosine rounded to 14 bits, the odd part of outputs 1 and
3 negated, each part cut to 6 bits); and blocks chosen to sit a step from rounding the other way
(`idct-row-even-near` and its fellows) showed what several inputs do together that each doesn't
alone. Pinning the sum for inputs 2 and 6 to its last bit over a sweep (`idct-even-pinned`) showed
the weight of one depending on the *sign* of the other, which is what a table read by the inputs'
bits does. The first pass then fitted with nothing changed but its widths. The suites are in
`scripts/ipu-probe`, and the fitting scripts in `experiments/models/ipu-*.py`.

### A macroblock with no blocks coded

The `bdec-empty` suite decodes non-intra macroblocks whose coded block pattern is 0, as Gran
Turismo 4 sends, each starting a stream: in a real one VDEC reads a header before each, and a
coded macroblock followed straight away by the pattern's eight zeros makes BDEC look for a
start code instead. In MPEG-2, with Gran Turismo 4's settings or plainer ones, DC reset or not,
field DCT or not, every one matches: 9 bits read, a CBP of 0, nothing coded.

- **MPEG-1 has no code for a pattern of 0, and a PS2 takes it as an error:** ECD set, no bits
  read, a CBP of 0, and BDEC not finishing.

### IDEC

The `idec` suite decodes slices of intra macroblocks with IDEC, straight to pixels, as Gran
Turismo 4 does (RGB32, the nonlinear quantiser, intra VLC table 1, DC precision 2), and with
each of IDEC's own options. A PS2 reads the slice as the manual has it: the first macroblock without an address increment, each after with a 1, a type of 1, or
01 with a new quantiser, the DCT type when DTD asks, and an increment of 0 an error that ends the slice. RGB16, dithering and the signed offset come out as CSC's.

- **After IDEC, IPU_CTRL's CBP is 0x3F,** every block coded, as after an intra BDEC.
- **A few pixels differ,** in 10 of 10 slices: most by 1 or 2, some by more, gathered in a
  macroblock or two of a slice. That's the inverse DCT's last samples, as in the BDEC suites,
  which differ in about as many macroblocks; it isn't shown pixel by pixel.

SETVQ, which every game sends a few times, only loads the colours PACK's 4-bit output uses, and
no game measured uses PACK, so it's left unprobed.

### Channel 4 in chain mode, and resuming it

The `chains` suite feeds the IPU a DMA chain on channel 4, as Okami and Gran Turismo 4 do, and
reads the stream back with FDEC, 32 bits at a time, so the order the data came in shows. CNT,
NEXT over data, an empty NEXT, REF and REFE all deliver as the manual says.

- **Started again partway through a tag's data, the channel goes by CHCR's TAG field as
  written,** and keeps nothing else of the tag it read (`chain-interludes`, 2026-12-02). With
  a REF or a REFE in flight alike, TAG written back as a REFE or an END ends the chain when the
  data does, with the next tag unread; written as a REF, a NEXT, a CALL or a RET it goes on to
  the tag at TADR; written as a CNT, to the tag after the data; and a tag's interrupt bit
  written there ends it only with TIE. A normal transfer on the channel between the stop and
  the start changes none of this, and afterwards CHCR reads as it was written for that
  transfer. So a program that borrows the channel partway through a chain has to put TAG
  back, and Gran Turismo 4 does, around every picture of a film: it stops the chain, sends the
  picture's macroblocks through the same channel for their colours, and starts the chain
  again with the CHCR it read at the stop. The first reading of this, in November, was that
  the channel kept what its tag said whatever was written: its one case had stopped between
  two tags, with nothing in flight, which the channel's bursts below explain.
- **A CNT in flight started again as a REF** reads its next tag from where TADR was left, and
  sends the CNT's own data again: TADR hasn't moved past a CNT's data until that data ends.
  The emulator keeps it at the CNT's tag likewise since 2026-12-02, and every command of
  `chain-interludes` is the console's.
- **Started with no data in flight, the channel reads the tag at TADR whatever TAG was
  written.** A chain run to its END and started again with QWC 0 and TAG a REFE, a CNT, a
  NEXT, a REF or an END does the same each time: it reads the END again, where TADR stayed,
  and sends that END's data a second time (`experiments/2026-12-02/ipu-chain/restart.py`).
  So CHCR's TAG counts only for data already going.
- **CHCR's direction bit reads 1 on channel 4** whatever is written.
- **A CALL delivers nothing:** with a CALL as the chain's first tag, nothing reaches the IPU,
  and the first FDEC waits for ever. The manual has CALL and RET only on VIF0, VIF1 and the
  GIF, which have an address stack. No game measured sends one there.
- **The channel stops at a CALL or a RET** (`experiments/2026-12-02/ipu-chain/call.c`,
  2026-12-02). The tag is read: CHCR's upper half holds it, QWC its count, MADR the address
  after it, and TADR still the tag's own. Then STR is clear, the channel's bit of D_STAT is
  set, and none of the tag's data has gone, first in the chain or after a CNT, a CALL or a
  RET alike. The emulator does the same since that day.
- **With nothing in the stream FDEC waits before it skips:** BP stays where it was, where the
  emulator had moved it on by each waiting FDEC's count.
- **An emptied stream leaves one of its words showing**
  (`experiments/2026-12-02/ipu-chain/stale.c`, 2026-12-02). After a reset or a BCLR, the low
  half of IPU_CMD and of IPU_TOP both read a word of the data that was there, not the last
  result: the IPU takes its stream 64 bits at a time, and the word is the first 32 of the 64
  two on from those FDEC was reading, or of the last 64 fed where the data ends sooner. With
  word *i* of 2, 4 and 12 quadwords read *n* at a time, *n* from 1 to 20, it is word
  2⌊(*n*−1)/2⌋+4 every time, held at the last pair. IPU_TOP's top bit is set with it, and an
  FDEC then left waiting shows the same word in both. This was `chains`' last difference: the
  suite resets the IPU between cases, and the CALL's FDECs showed the case before's word.
  What IPU_TOP's low half shows when a stream runs dry without being emptied isn't measured;
  the emulator shows IPU_CMD's there too.
- How much the chain has fed when a command runs isn't known to the probe, so the stream's
  position isn't compared for these, only what FDEC shows.

### How channel 4 feeds the IPU

The IPU asks for data only when its input FIFO is empty, and is then sent 8 quadwords, all it
holds (`chain-feed`, 2026-12-02: a chain is read some words in with FDEC, the channel stopped,
the input emptied and the channel started where it was, so the next word shows how much had
gone). From 1 to 27 words in, 8 quadwords have gone; from 28 to 59, 16; at 64, 24. In normal
mode the `fdec` suite's counts step the same way.

- **The next quadword is taken with 32 bits or fewer left.** 28 words in is 96 bits into the
  seventh quadword, and the eighth has already left the FIFO, which is what empties it. IPU_BP's
  FP reads 2 from there.
- **The 8 stop at the end of a tag's data.** After a CNT of 2 to 7 quadwords the channel is
  found between tags, the next one unread, until the FIFO empties again; after a CNT of 1, which
  the IPU takes at once, the next tag's first 8 have gone.

## In the emulator

What the emulator does with what's above, kept apart from it: none of this is the console's.
How closely it matches each suite is in [accuracy-status.md](../accuracy-status.md).

**The manual, the tables and real software.** A command runs to completion when its data is there, and otherwise stays busy
and resumes as it arrives, drawing bits from its input only as it needs them, so channel 4
stalls when the FIFO is full. A macroblock's length isn't known in advance, so BDEC decodes from
a copy of the read position, starts again with more data if it runs out, and commits its bits
and DC predictors only once it has decoded whole.

**An error sends what was decoded before it, by plane.** Which errors leave the IPU busy until a reset is a fit to the cases measured, not a rule (see Open): an error in any luma block but the first, or the second after a coded first. Stuck, the IPU runs no command; a BCLR changes nothing, and any other takes CBP away.

**Channel 4 in chain mode, and resuming it.** Only channel 4 is measured stopping at a CALL or a RET; the scratchpad's and SIF's channels, without a stack either, follow the tag here. A chain started with data to go takes its end from CHCR's TAG as written, on every channel, though only channel 4 is measured. TADR stays at a CNT's tag until its data ends, on every channel likewise, though only channel 4 is measured.

## Open

- **Which BDEC errors leave the IPU busy until a reset,** and why: errors in the third and fourth
  luma blocks of a fully coded macroblock do, and one in block 1 with block 0 not coded does too,
  but one in block 1 of a fully coded macroblock doesn't. The emulator's fit covers those and
  guesses the rest. Until 2026-12-02 it wasn't modelled, as Gran Turismo 4 then stalled: its
  menu films met errors a console's never does, which were the emulator's own, a chain that
  ran on past its end ([discoveries.md](../discoveries.md)).
- **What the IPU is doing after a macroblock's blocks ran on twice,** busy for good.
- **Why** IPU_CMD reads 0x00010000 after an error.
