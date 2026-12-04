# The VIFs, the GIF and DMA

What a PlayStation 2 does between the EE's memory and its vector units and GS: the DMAC's chains,
the MFIFO and the scratchpad's channels; what the VIFs write to VU memory, and how fast; and the
GIF's channel and paths. It's written for anyone writing VIF or GIF packets or DMA chains, or
emulating them, who needs more than the EE User's Manual says, and it's the one place this
project keeps what it knows about them: [discoveries.md](../discoveries.md) only tells the story of
the surprises, and links here. The vector units themselves are in [vu-hardware.md](vu-hardware.md),
the GS's drawing in [gs-hardware.md](gs-hardware.md), and the IPU's channels in
[ipu-hardware.md](ipu-hardware.md).

Each fact says how it's known:

- **Measured:** on a console, by a probe in `tests/hardware`.
- **Manual:** stated in the EE User's Manual.
- **Observed:** in the BIOS's or a game's code, or in what they do on the emulator.
- **Recalled:** taken from PCSX2, and good enough for the games so far.

What the emulator does with each of these is kept apart, at the end, under
["In the emulator"](#in-the-emulator).

## How it's measured

Everything measured here was measured on one console, a SCPH-30001 ([which one, exactly](README.md#the-console)), a networked PS2 running ps2link. The data
is in `tests/hardware/results`, and each script repeats its measurements, with `--offline` to
compare the emulator with the saved answers.

- **`scripts/vif-unpack-probe`** makes VIF packets: the codes that set up an UNPACK (STCYCL,
  STMOD, STMASK, STROW, STCOL, BASE and OFFSET), then the UNPACK and random data, at random over
  every format, signedness, cycle, mode and mask, with and without TOPS. In every packet the
  UNPACK's code is the first word of a quadword, so its data starts in the second.
  `tests/hardware/vif_unpack_probe.c` resets VIF1, fills VU1's data memory with a pattern, sends
  a packet through DMA channel 1 in normal mode, and sends back the memory and every VIF1
  register. ITOP and TOP aren't compared: only MSCAL sets them, so on a PS2 they keep what an
  earlier program left, and a reset doesn't clear them.

  A test can also be a DMA chain, which the probe starts on channel 1 in chain mode with TIE set,
  relocating the tags' addresses to where the packet landed, and sends back the channel's
  registers afterwards too. Or it can go through the MFIFO: the probe copies the packet to the
  scratchpad, points D_RBOR and D_RBSR at a ring of 64 quadwords, sends the packet into the ring
  from a given place on channel 8, and has channel 1 drain the chain from there, with D_CTRL's
  MFD set for VIF1.

  Its suites: `mfifo`, chains of CNT and REF tags through the MFIFO, from places that make them
  wrap round the ring's end; `resumed`, a chain started partway through a tag's data, with
  each tag CHCR could hold; `mfifo-tte`, the same with TTE and codes in the tags, with TIE and
  without, and channel 8 started with DIR set; `programs`, an MPG of small microprograms that log TOP and ITOP
  (with XTOP and XITOP) to data memory each time they run, started by MSCAL, MSCNT and MSCALF
  among BASE, OFFSET, ITOP, flushes and UNPACKs to TOPS; `chains`, every kind of tag, CALL and
  RET to three deep, IRQ with TIE, tags with no data, and random chains of them; `formats`, every
  format both ways, the cycle 4 of 4; `cycles`, CL and WL of every relation for a few formats,
  some masked; `modes`, every mode with masks and TOPS; `fill`, filling behind every format;
  `codes`, the interrupt bit on codes of each kind, MARK, MSKPATH3, DIRECT and DIRECTHL, and the
  flushes after MSCAL; `vif0` and `vif0-programs`, VIF0 as games use it; `vif-timing`, `-2`
  and `-3`, how fast the VIFs go; and `edges`, a CL or WL of 0, UNPACKs off the end of memory
  and with no data, and MSKPATH3 in GIF_STAT.
- **`scripts/vif-probe`** sends VIF1 a chain whose UNPACK runs on through a tag.
- **`scripts/gif-packet-probe`** sends the GIF chains on its own channel and into and out of the
  scratchpad, drawn and read back from VRAM; and the GS probe sends packets through any path
  (see [gs-hardware.md](gs-hardware.md)).
- **`scripts/gif-probe`** and **`scripts/gif-dma-probe`** read GIF_STAT and the GIF's tag
  registers after packets left unfinished, or chained with TTE.
- **`scripts/vpu-stat-probe`** reads VPU_STAT, VIF0_STAT and D0_CHCR as fast as the EE can
  while transfers to VIF0 run.
- **`scripts/ee-probe`** times how the scratchpad's channels hold the bus, and
  **`scripts/ipu-probe`**'s `chains` how the IPU's channel resumes.

## The registers

- **The GIF's, VIF0's and VIF1's registers share one 4 KB page,** at `0x10003000`. *Observed:*
  the BIOS's "unknown GIF register" warnings were VIF registers.
- **VPU_STAT's bit 7 shows VIF0 at work,** and games depend on it: Katamari Damacy waits for
  VIF0's channel to stop, then for `VPU_STAT & 0x83` to clear, before reading what VU0's program
  left. *Measured,* with the EE polling VPU_STAT, VIF0_STAT and D0_CHCR: bit 7 is set through a
  transfer to VIF0 until the channel stops, VIF0 finishing within about 60 cycles of that, and
  after an UNPACK and an MSCAL it hands over to bit 0, VU0 busy. What it means exactly is open:
  see [Open](#open).
- **Reads of these registers are quick:** D0_CHCR 9 to 11 cycles, VIF0_STAT 8 or 9, and VPU_STAT
  through CFC2 7 to 11, even while the channel moves data. *Measured.* Starting the channel, its
  three registers written uncached, takes about 64 cycles.
- **A loop that polls them can't sample finely if it keeps its samples in main memory.**
  *Measured:* while VIF0's channel moves data, each store missed the cache and waited behind the
  transfer, and the loop sampled every 130 to 400 cycles; with its samples in the scratchpad,
  every 34 to 48. `vpu-stat-probe`'s first runs, which kept them in memory, had seen the channel
  stop 200 cycles before bit 7 cleared, an MSCAL alone set bit 7, and NOPs alone hold it for 220
  cycles, none of which a finer loop shows.

## DMA

### Chains

Every tag does as the manual says, on VIF1's channel, VIF0's, the GIF's, into the scratchpad and
out of it, and so do the channels' registers afterwards: CNT, NEXT, REF and REFE, REFS, CALL and
RET to two deep, END, tags with no data, and with TIE a tag's IRQ bit stopping the chain once that
tag's data has gone, an empty NEXT's straight away. *Measured.* Besides:

- **A third CALL stops the channel.** A CALL with both addresses already on the stack (ASP of 2)
  stops the channel there without sending the tag's data: CHCR keeps the CALL and an ASP of 2,
  TADR the tag's address, MADR its data's, and QWC its count. The stop raises the channel's interrupt status in D_STAT, as an IRQ tag or an END
  does (`vif-unpack-probe`'s `leftovers` suite).
- **A channel started again partway through a tag's data goes by CHCR's TAG as written.**
  *Measured* on the IPU's channel 4 ([ipu-hardware.md](ipu-hardware.md#channel-4-in-chain-mode-and-resuming-it)):
  a REFE or an END written there ends the chain with the data, whatever tag was read, and a
  REF goes on to the next tag, even after a REFE.
  The same *measured* on VIF1's channel (`vif-unpack-probe`'s `resumed` suite), with TTE as
  Tekken Tag Tournament resumes it and without: a CNT written there finds the next tag after
  the data whatever TADR says, a REF or a NEXT finds it at TADR, an END ends the chain, and a
  CNT with its IRQ bit ends it with TIE and goes on without. With TTE the tag in CHCR gives the
  VIF no codes, having given them when it was read; the tags read afterwards do, one read a
  second time among them.
- **Stopping a channel keeps its tag.** *Manual, observed.* Only STR can change while a channel
  runs. The kernel's `SifSetDma` stops SIF1 by writing 0 to `D6_CHCR`, reads it back and sets
  `0x184` to carry on; a cleared tag reads as REFE, which ends the chain after its data.

### The direction

- **VIF1's channel can run backwards.** *Observed.* With FDR set in `VIF1_STAT` and channel 1
  started with DIR 0, the channel reads from VIF1, as Sonic Genesis Collection does to read a
  picture back from the GS.
- **Channel 0's DIR reads 1** whatever is written. *Measured.* Katamari Damacy starts VIF0 with it
  clear, and the transfer goes as usual.

### Tags with TTE

What becomes of a tag's quadword when CHCR's TTE is set depends on where it goes. *Measured:*

- **A VIF takes only the tag's upper half,** as two VIFcodes or as data, in the middle of a
  command too: an S-32 UNPACK of 16 words that runs on through a tag leaves VU1's memory with the
  12 words before the tag, the tag's upper two, then the first two words after it. Tekken 5's
  film depends on it, with a V2-32 UNPACK whose data runs through a REF, a tag's upper half and
  its quadword.
- **The GIF's channel sends no tag at all.** After a chain with TTE, GIF_STAT reads idle and
  GIF_TAG0 to 3 hold the last packet's own GIFtag, whatever the DMA tags' upper halves say. The BIOS's PS2 logo chains its PATH3 packets with TTE and those halves zero.
- **Into the scratchpad (SPR-to), each tag's whole quadword lands ahead of its data,** the DMA
  tag in the lower half and what was in the upper. Tekken Tag Tournament's character select
  screen depends on it.

### The MFIFO

*Recalled, then measured.* With D_CTRL's MFD set, channel 8 fills a ring buffer at D_RBOR, D_RBSR
in size, from the scratchpad, and the drain, VIF1's channel or the GIF's, follows a chain through
it. Channel 8 follows destination tags in chain mode, as SIF0 does: CNT and CNTS go on, END stops
after its data. It wraps its MADR within the ring; the drain wraps its TADR, and the MADR of data
that follows a tag, reads no further than channel 8 has written, and caught up waits with
D_STAT's MFIFO-empty flag set until channel 8 writes again. The rules are PCSX2's; the probe's
`mfifo` and `gif-mfifo` suites hold them to the console, with chains wrapping round the ring's end
and REF tags reaching outside it. `mfifo-tte` has the drain started with TTE, each tag's upper
half carrying two codes that leave their mark in VIF1's registers, with TIE and without, and
channel 8 started with DIR set, as Final Fantasy X and Tekken Tag Tournament start them: a tag
read from the ring gives the VIF its codes as one read from anywhere else does, a tag in the
ring's last quadword too, and channel 8's DIR changes nothing.

### The scratchpad's channels

- **A scratchpad transfer holds the bus, and the EE's access to any DMAC register waits for it.**
  *Measured.* A read of QWC just after starting a transfer of 1,000 quadwords returns 0, some
  2,500 cycles later, at about 2.5 cycles a quadword either way; and two transfers set up back to
  back, as Final Fantasy X does, both land whole. (The R5900's loads don't wait for their result
  until it's used, which hid this at first.)
- **SADR keeps whole quadwords within the scratchpad, and these channels' MADR no top bit.**
  *Measured* (`scripts/fpu-probe --set scratchpad`, 2026-12-02, 58 results). SADR reads back
  as what was written and `0x3FF0`, so a transfer always starts on a quadword and
  `0x81234028` is `0x20`. MADR on channels 8 and 9 reads back and `0x7FFFFFF0`: the top bit,
  which on other channels means the scratchpad, is dropped, and a transfer started with it
  goes to and from memory.
- **Interleave mode moves TQWC quadwords, then passes over SQWC of memory.** *Measured*
  (`scripts/fpu-probe --set interleave`, 2026-12-02: 12 pairings of skip and run each way,
  176 results). SADR goes straight on through the scratchpad; MADR steps over D_SQWC's SQWC
  quadwords after each run of its TQWC, after the last run as well, so 3 quadwords in runs
  of 1 with 1 skipped leave MADR 6 on. A skip of 0 is a plain transfer. The manual has the
  mode; the last run's skip is the console's. **A TQWC of 0, or a QWC that isn't a multiple
  of TQWC, never ends on a PS2** by ps2autotests' account, and wasn't asked here, since
  these channels hold the bus and only a reset would stop it; the emulator ends such a
  transfer when QWC runs out.
- **Channel 9's DIR reads 1,** whatever is written, as VIF0's channel's does; channel 8's
  reads 0 when written 0. *Measured,* the same set.
- **The same for the channel feeding the MFIFO.** *Measured:* with a ring of 256 quadwords and 32
  to write, a read of QWC 48 cycles after the start returns 0, about 100 cycles later.

## The VIFs

### What's the same as the manual says

Every format's elements, signed and unsigned, skipping, masks choosing data, row, column or
protection field by field, offset and difference modes, and TOPS, for every format but V4-5.
Starting VU1: the double buffer's TOPS flipping between BASE and BASE + OFFSET at each start, TOP
and ITOP as a program sees them, through MSCAL, MSCNT and MSCALF, and MPG. MARK, MSKPATH3, DIRECT
and DIRECTHL, and the flushes after MSCAL. *Measured.*

### The interrupt bit

Any code with bit 31 set stalls VIF1 once the code is done, as the manual says, with STAT's VIS
and INT set and CODE holding the code, whether it's a NOP, STCYCL, ITOP, BASE, STROW or UNPACK,
except a MARK. *Measured:*

- **A MARK's interrupt bit raises the interrupt without stalling.** STAT shows INT, not VIS, and
  the codes after it run.
- **Stalled, STAT's VPS reads 2,** decoding a code.
- **The FIFO's count leaves out two quadwords** besides the one being decoded: with 1 quadword
  behind the stall it reads 0, and with 11 it reads 9. That's only measured stalled at an
  interrupt.

A reset of VIF1 leaves MARK as it was, so each test sets its own first. Games use the stall as an
interlock: Tekken 5 ends its VIF1 chain with a NOP carrying the interrupt bit, and its GIF chain
with an IRQ tag, whose handler clears VIF1's stall with FBRST.STC, so VIF1 waits for PATH3 each
frame.

### The fields a vector hasn't got

The manual leaves them undefined. A PS2 writes (*measured*):

- **V2:** Z is X. W is Y, if Y is in the same 64 bits of the transfer as X; otherwise 0, which
  happens only for V2-32 starting in a word's second half of 64 bits.
- **V3:** W is the next element of the data, if that's in the same 64 bits of the transfer as the
  vector's Z; otherwise 0. So whether a V3's W is data depends on where in the transfer the vector
  falls: V3-32 vectors alternate, V3-16 vectors go yes, no, yes, yes, from the second word of a
  quadword.

Both fit the VIF holding its data 64 bits at a time, and reading what's left in the 64 bits it
has. It depends on where the data starts: tests that start it one word into a quadword all show a V2-32's W as 0, and data starting on a quadword, as in the `leftovers` suite, shows it as the vector's Y.

### Filling

When WL is more than CL, the vectors written without data aren't the row: they're the data at
the next vector's start, not taken, decoded as a V2 of the same element size (the next element,
then the one after it if that's in the same 64 bits of the transfer, else 0, then those again),
broadcast for S formats, and for V4-5 the next pixel decoded. Masks and modes treat it as data.
The VIF waits for that data, so a filled vector whose look-ahead starts the next quadword waits
for it. *Measured:* this fits every filled vector of the fill suite whose look-ahead had its data; what's left is V4-5 under masks and modes, and mode 3, below.

- **A look-ahead that finds the FIFO empty doesn't wait: it fills from the last data read**
  (`experiments/2026-12-02/vif-fill/edge.py`, 2026-12-02, UNPACKs of seven formats behind 0 to
  15 NOPs with every element numbered). Where the next vector starts a quadword that hasn't
  arrived, a V3-32's filled vector is that vector's own z, and 0 for y; a V4-32's is its z and
  w. Both read as the usual decoding, a V2 of the same element size, of what the VIF last
  took: the last element alone for a V3, the last two for a V4. This was the two vectors of
  the `fill` suite that didn't fit, both V3-32 at the end of the transfer's eighth quadword,
  which is where the DMA's first burst ends.
- **Whether it starves is a matter of time,** and so says something of the DMA's pace. At the
  first burst's end, of 15 look-aheads: V3-32 and V4-32 starve when 7 vectors or fewer were
  read before (and filled behind), not after 8 or 9; V2-32 and V4-16 don't after 7, 8 or 9.
  Later quadwords starve now and then too: behind 9 NOPs a V4-32 starves at quadwords 8, 9
  and 11 and not 10 or 12, so the second burst doesn't come a quadword a bus cycle from the
  VIF's side. With the times measured since ("How fast the VIFs go"), 14 of the 15 at the
  first burst's end go as the console's in the emulator, and none of the four later ones.
- **Slowed by more filled vectors, the VIF shows the DMA's bursts**
  (`experiments/2026-12-02/vif-fill/pace.py`, 2026-12-03: CL 1 with WL 2 to 6 in four formats,
  916 look-aheads at quadwords' starts). A V4-32 with one vector filled behind each read
  starves at every eighth quadword of the transfer, 8, 16, 24 and on to 48, and hardly
  anywhere else: the DMA sends 8 quadwords, and the next 8 aren't there when the VIF is
  through them. With two filled behind each it starves at the first such place or the second
  and then never; with three or more, never. V2-32, V4-16 and S-32, which read less than a
  quadword a vector, never starve but once. So the bursts come more than 8 V4-32 vectors with
  one fill apart, and about 8 with two. Three look-aheads are split, the first vector filled
  behind a read starved and the second fed: the quadword came between the two writes.
- **This and the load times agree once a vector costs what it does,** two cycles read or
  filled whatever its words, and a write waits for the program's loads ("How fast the VIFs
  go"): 903 of these look-aheads then go as the console's in the emulator, where a word a
  cycle and a fill at three got 882, and the `vif-timing` suites gain with them.
- **After an UNPACK's last data**, the look-ahead reaches what follows it, the next codes, read
  as data and still read as codes after: a MARK after the data fills a V4-32's x and z, STROW's
  code and first word its x, y, z and w. Past the quadword the data ended in, the VIF waits for
  the next and fills from it (`vif-unpack-probe`'s `leftovers` suite).

Only Gran Turismo 4 fills, among the games measured, with masks that choose the row for every
filled field, which hides this.

- **A CL or a WL of 0.** *Measured* (`vif-unpack-probe`'s `edges` suite, 2026-12-02: every CL
  from 0 to 5 with every WL from 0 to 8, 12 vectors each). With a WL of 0 the first CL vectors
  are read and every one after is filled, as if WL had no end. With a CL of 0 nothing is read
  at all: every vector is filled from the word after the UNPACK's code, which then goes on to
  be read as a code itself. CYCLE reads back the zeros as written. The manual gives neither.
- **NUM after an UNPACK with no data behind it** reads the vectors still to come, and for an
  UNPACK of 0, which means 256, VIF1's reads 256 and VIF0's reads 0: VIF0's NUM has 8 bits.
  A reset leaves it 0. *Measured,* the same suite.
- **An UNPACK that runs off the end of VU1's memory goes on from its start,** with or without
  TOPS added. *Measured,* the same suite; the emulator already did.

### Mode 3

Mode 3 writes the data as it is, and keeps it in the row: each field the mask takes from the
data sets that field of the row, and so does a field the mask protects, though memory there is
left alone; a field the mask gives the row or the column leaves the row as it was. *Measured.* No game measured uses it.

### V4-5 with masks and modes

V4-5's fields go in two halves, x with y and z with w: where the mask puts the row or the column
in x, y comes out 0 whatever the data says, and the same for z and w; data or protection in x
leaves y be. Offset mode adds nothing to V4-5, and difference mode keeps it in the row as mode 3
does, but a protected field leaves the row alone, where mode 3 itself keeps the data there.
*Measured* (the `leftovers` suite for the column and protection). No game measured uses V4-5.

With these, every test of every VIF suite of UNPACKs matches.

### VIF0

The `vif0` suite runs packets through VIF0, its DMA channel 0 and VU0, as games use it: Tekken
Tag Tournament sends thousands of chains a second there, started with TTE, of CNTs carrying
codes in their tags and an empty END, and their data MPGs, STCYCL, STMASK and STMOD. The probe
sends VU0's code memory back for MPG, and its data memory otherwise. *Measured:*

- STCYCL, STMASK, STMOD, ITOP, MARK, MPG and FLUSHE do as on VIF1, and so do the chains with
  TTE: CNT's tag gives VIF0 its two codes, and the empty END its own. UNPACK, which no game
  measured sends to VIF0, writes VU0's data memory as on VIF1. MPG past the end of VU0's 4 KB
  of code memory wraps to its start.
- **VIF1's own codes stop VIF0 with ER1.** OFFSET, BASE, MSKPATH3, FLUSH, FLUSHA, DIRECT and
  DIRECTHL each leave STAT at 0x2002, ER1 and decoding, CODE holding the code, and nothing after
  it runs; no interrupt is raised. Now they stall it; cancelling goes on
  after the code. With ERR's ME1 set, the code passes: STAT shows no error, and the codes after
  it run (`vif-unpack-probe`'s `leftovers` suite).
- **A reset leaves CYCLE, MODE, MASK, ROW and COL as they were**, on VIF0 as on VIF1; the
  console's VIF0 holds leftover ROW and COL from before. Each test after the first sets them.

### How fast the VIFs go, against the programs they start

Two kinds of probe time a VIF by the VU it feeds, whose program runs a pair a cycle.

The `vif-timing` suites send an UNPACK of A, an MSCAL of a program that waits N pairs and then
loads what A wrote, and an UNPACK of B to the same place behind it, on VIF0 and on VIF1; what
each load returns says whether B had landed by then. `vif-timing-2` keeps the packet's layout
fixed and moves only the MSCAL's start and K NOPs before B; `vif-timing-3` lands 24 vectors
behind it, loaded on 24 cycles in a row, for N from 0 to 80 and K from 0 to 7.

The `vif-timing-4` suite sends an MSCAL of a program of NOPs with one group of loads of a
cell, and behind it a stream that writes a count to the cell again and again; the MSCAL's
address puts the first load on any cycle wanted, so nothing the program does disturbs the
stream before it's looked at. It has the loads 8 cycles in a row, a cycle a test, and every
other cycle, which leaves the writes their pace, over 17 kinds of stream
(`experiments/2026-12-04/vif-joint/` has the scans it came from, and
`timing4.py` there reads its answers as counts by cycle). *Measured* with it, 2026-12-04:

- **A write to the VU's memory waits while the VU's program uses it.** With a load or a store
  on every cycle, not one UNPACK lands, for 2,000 cycles on VU1; with a load every other cycle
  the writes go on at their own pace. LQ and SQ are measured; the other loads and stores
  aren't.
- **A code takes a cycle, an UNPACK two, and each vector it writes two more, whatever the
  format.** One vector a code lands every 4 cycles as S-32, S-16, S-8, V2-32, V2-16, V2-8,
  V3-32, V3-16, V3-8, V4-32, V4-16, V4-8 and V4-5, masked or not, signed or not; the vectors
  of a long V4-32 land 2 cycles apart, four words each; and 3 V4-32, 4 V3-32, 6 V2-32 and 12
  S-32 with one S-32 behind them put that one at 12, 14, 18 and 30 cycles. A NOP, STCYCL,
  OFFSET, BASE, ITOP, STMOD or MARK before each UNPACK adds 1, STMASK and its word 2, and
  STROW or STCOL and their four words 4, or 2 where the four are a quadword to themselves
  (one stream, each place in the quadword once). MPG's words aren't measured.
- **A write held by loads lands in the first cycle without one,** and the VIF goes on
  meanwhile: behind 8 loads in a row the next load sees the write that waited, and the one
  two cycles on the write after it.
- **A filled vector takes two cycles as well,** and so does a write that skipping moves on:
  WL 2 with CL 1 lands a pair every 6, WL 4 every 10, and CL 2 with WL 1 two vectors every 6.
- **The DMA fills the FIFO in bursts of 8 quadwords,** a bus cycle apart. VIF0's FIFO holds 8:
  the next burst's first quadword is taken about 38 cycles after the VIF takes the last
  burst's sixth, which leaves the FIFO two, the two a VIF holds ahead of the one it decodes
  ([the registers](#the-registers)). So a long V4-32 goes 8 vectors in 16 cycles and then
  waits, 48 cycles a burst, steadily from the first: its bursts' first vectors land at 4, 50,
  100, 146, 196, 242 and 290 cycles. A stream that writes slower waits less: one S-32 a code,
  two a quadword, waits 18 cycles between bursts. VIF1's FIFO holds 16, so it has room for
  the next burst while it works on the last, and its bursts begin about 40 cycles apart: 40,
  80, 120, 166, 200 and 250.
- **A program starts 4 cycles after its MSCAL is taken.**
- **VIF1's timing varies from run to run,** VIF0's less: the same stream run twice may land
  its writes 2 cycles apart on VIF1 from the start, and after the first burst a few cycles
  apart on either, now and then 20 or 30. Once in a few hundred loads one returns a count
  two or more behind the loads either side of it.
- **A program polling the DMAC and the VIF slows the first bursts.** `vpu-stat-probe`, whose
  EE reads VPU_STAT, VIF0_STAT and D0_CHCR in a loop, sees 32 V4-32 vectors end at 373 cycles
  and 64 at 602, about 125 and then 57 cycles a burst, before it settles at 48; here, with
  the EE waiting and reading nothing, the bursts are 48 apart from the first. What the reads
  do to the channel isn't measured.

**The old rule, a word a cycle, was the loads' doing.** B's V3-32 vectors in `vif-timing-3`
seemed to land three cycles apart, a cycle a word. They land two apart, and the suite's loads
on cycles in a row hold them: the model with these rules and that wait
(`experiments/2026-12-04/vif-joint/model2.py`) gets 98.7% of VIF0's 4,398 loads and 96.7% of
VIF1's, and without the wait 92.4% and 88.7%. It also gets 1,365 of the 1,383 starved and fed
look-aheads of `experiments/2026-12-02/vif-fill/pace.py`, where a word a cycle got 1,340.

## The GIF

- **GIF_STAT's M3P, bit 1, is VIF1's MSKPATH3,** set by the code with the mask and cleared by
  the one without. *Measured* (`vif-unpack-probe`'s `edges` suite). M3R, bit 0, is the GIF's
  own, from GIF_MODE.

- **PATH3 stopped partway through an IMAGE packet holds the GIF.** *Measured* with
  `scripts/gif-probe`: PATH3 gets an IMAGE tag for four quadwords and only two of them, then VIF1's
  DIRECT gets a packet writing SIGNAL. SIGNAL doesn't reach the GS, and GIF_STAT shows PATH3 still
  active (`0xE00`), until PATH3's other two quadwords come. GIF_MODE's IMT bit makes no
  difference, with two quadwords waiting or with twelve of twenty, more than one of its
  eight-quadword slices; GIF_STAT shows it in bit 2. A packet whose
  data simply runs out keeps PATH3 active the same way.
- **GIF_CNT's upper field counts PATH3's quadwords since power on.** Bits 20 to 29, where
  the manual has an address in VU1's memory, go up by one for each quadword the GIF takes
  from DMA to PATH3, tags and data alike, 2 for a packet of one loop and 61 for one of 60,
  around 1,024. A reset of the GIF doesn't clear it, a pause doesn't move it and no wait
  does, and it reads the same while running and paused. A packet whose data is done and
  that hasn't ended leaves the count one further on, as the GIF waits for its next tag; that
  tag then adds nothing, and a reset in between keeps the one. With TTE a chain's tags add
  nothing. So what it reads at first is the console's history: 0x231, 0x264 and 0x6FF in
  three runs through ps2link (`experiments/2026-12-02/gif-cnt`, 30 transfers, each step the
  emulator's; `gif-dma-probe` holds it from its first test's reading).
- **GIF_P3TAG holds PATH3's last tag's NLOOP and EOP** after DMA to PATH3, whatever the mode,
  though the manual says only in IMAGE mode. *Measured* with `scripts/gif-dma-probe`.
- **A GIFtag's PRE sets PRIM only in PACKED mode.** *Measured* by the GS probe's packet suites,
  which draw with every packed format and descriptor, junk in their unused bits, fog and the
  vertex flag that holds a kick back, REGLIST, IMAGE, NLOOP 0, sixteen registers and PRE, through
  PATH1, PATH2 and PATH3: a PS2 ignores PRE in REGLIST. All the
  rest matched.
- **The GIF's channel, and the scratchpad's.** *Measured* by `scripts/gif-packet-probe`. Its
  `gif-chains` suite sends GIF packets on the GIF's channel in chain mode, three strips to a cell:
  every kind of tag carries its data in order and skips what it should, NEXT over a decoy, REF
  and REFE elsewhere, CALL to two deep with data on the CALL and the RET, empty tags of every
  kind, a packet split across a CNT and a REF, and REF from the scratchpad. Its `gif-scratchpad`
  suite chains into the scratchpad, then sends it to VRAM as an IMAGE and reads it back exactly;
  a normal transfer out of the scratchpad to memory matches too. And `gif-mfifo` has the GIF
  drain the MFIFO, as Tekken Tag Tournament does: chains SPR-from puts in a 64-quadword ring,
  drawn from the ring's start and from places where they wrap round its end.
  `gif-scratchpad-normal` sends to the scratchpad in normal mode with TTE set, as Tekken Tag
  Tournament does: normal mode has no tags, and the bit changes nothing, the data's first
  quadword going with the rest even when it would read as a tag. `gif-read-with-tte` reads VRAM
  back through VIF1's channel started with TTE and TIE, as Gran Turismo 4 starts it: the same
  data comes back with either bit, both or neither.

## In the emulator

What the emulator does with what's above, kept apart from it: none of this is the console's.
How closely it matches each suite is in [accuracy-status.md](../accuracy-status.md).

**The scratchpad's channels.** An access to a DMAC register finishes a running scratchpad transfer first; one
feeding the MFIFO goes as far as there's room, a quadword short of the drain's read position, as
the source waits while the ring is full. The EE isn't charged for the wait.

**How fast the VIFs go, against the programs they start.** Both VIFs go as measured: each works out its FIFO's deliveries itself,
since the channel from the DMAC holds a lookahead's worth between domains; a vector's write
runs its VU up to the cycle before, waits while the program's next pair loads or stores, and
lands; and VU1 runs no further at once than VIF1's next burst. How many of each suite's tests
match is in [accuracy-status.md](../accuracy-status.md). VIF0 at this speed needs VPU_STAT's
bit 7 (see [the registers](#the-registers)): without it Katamari Damacy read VU0's results
before the program had made them. The playable emulator's VIF1, where it isn't caught up
word by word, counts a write's two cycles and doesn't wait for the program.

### What the emulator does besides

- **A tag waits until its upper half fits in the VIF's FIFO.** A full FIFO had thrown the half
  away under heavy VIF traffic, so the data after it ran as codes.
- **A stream between domains keeps each item in the writer's channel until the reader takes it
  out** (`MachineBuilder::connect`), so the EE's DMA sees the VIF's FIFO fill as a console's
  would, only later, and can't be more than the channel's capacity ahead. The reader tells the
  writer in batches of an eighth of the channel, and a channel whose peer is full sleeps until
  there's room.

## Open

- **The look-aheads that still starve differently:** 17 of 920 behind filled vectors, among
  them the four past the first burst's end, where the second burst doesn't come a quadword a
  bus cycle; and what makes VIF1's bursts, and now and then VIF0's, differ from run to run.
- **What the EE's DMAC access does while the channel feeding the MFIFO waits for room,** and
  exactly when the ring counts as full. A probe of it could hang the console.
- **The VIFs' timing where it isn't measured:** MPG's words; the loads and stores other than
  LQ and SQ, taken to hold a write as those do; whether a pair that waits for an operand
  holds it for as long; the DMA's bursts in chain mode and through the MFIFO; the FIFO's
  writes from the EE, which the emulator times as the DMA's; and STROW's and STCOL's words
  beyond the one stream. On VIF0 the second burst comes two cycles sooner behind a V4-32 a
  code than the rule gives.
- **When a channel ends and the VIF reads idle.** Polled straight after a packet of 3, 4 or 6
  quadwords to VIF1, the emulator shows the channel stopped and VIF1_STAT's low bits idle at
  the first poll, with the FIFO still counting 1, 2 or 4 quadwords. A PS2 asked the same
  through ps2mcp's `transfer` (2026-12-04) showed the channel stopped about 70 cycles on, the
  VIF idle about 32 after that, and STAT 0. The vectors land in the VU's memory on both.
- **VIF0_STAT's FIFO count and VEW,** which read differently from the console while a program
  VIF0 started runs.
- **GIF_CNT inside a packet, and before any.** Its upper field is measured (below). After a
  packet of one register a loop it shows no loops and one register; with loops or registers
  left it isn't measured, and the emulator gives the manual's. Before any packet a PS2 reads
  a loop of 1 and 15 registers there, which a reset of the GIF leaves. GIF_P3CNT read 0x200
  in every test of the record, though the manual has it the loop count where PATH3 was
  interrupted, and nothing interrupted it; the emulator gives that 0x200. It isn't a constant:
  the same probe read 0x41C0 throughout when another loader had started it, and a program's
  first read has given 0x100 and 0x140, so it holds something from before the program.
  `gif-dma` holds the emulator only to no test changing it. What
  sets it, and what it reads after an interruption, isn't measured. Whether PATH1 and PATH2 count in GIF_CNT's field.
- **What VPU_STAT's bit 7 means.** Polling D0_CHCR too, a PS2 shows bit 7 set until VIF0's
  channel stops; polling only VPU_STAT and VIF0_STAT, it clears about 250 cycles into a long
  transfer, though VIF0 works on to the same end. Whether the EE's reads of the DMAC change what
  the bit shows, or what the channel does, isn't known; nor when it first rises, as nothing in
  the first 100 cycles of a transfer can be seen (`vpu-stat-probe`).
- **What the EE's polling does to VIF0's channel.** `vpu-stat-probe`'s end times don't
  match (11 of its 41 tests do): the channel of 256 vectors of V4-32 stops at about 1,760 cycles on a
  PS2 under its polling and 1,590 here, of 128 at about 990 and 810, of 32 at 373 and 260. The DMA's bursts
  there are far apart at first, about 125 cycles, and settle at 48; `vif-timing-4`, whose EE
  reads nothing while it waits, shows 48 from the first burst, which is what the emulator
  does. A PS2's VIF0_STAT also shows its FIFO all but empty throughout, where here it holds
  what the burst brought. *Measured, 2026-11-26* (`vpu-stat-probe`'s `busy-` and `dir-`
  tests): V4-32 at 16, 32, 64, 128 and 256 vectors, the channel stopping at 124, 373, 602, 990
  and 1,761 cycles with VU0 idle and CHCR 0x100; within 10 of those with VU0 running a loop
  longer than the transfer; within 41 with CHCR 0x101, DIR set. The console varies by up to
  40 cycles from run to run.