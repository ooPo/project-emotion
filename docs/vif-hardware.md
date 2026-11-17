# VIF1, measured on hardware

What a real PlayStation 2's VIF1 writes to VU1's data memory for UNPACK, measured by sending it
packets made to order and reading the memory and VIF1's registers back. It's written for anyone
writing VIF packets or emulating the VIF, who needs more than the EE User's Manual says.

Everything here was measured on one console, a networked PS2 running ps2link. The data is in
`tests/hardware/results`, as `vif-*.in.gz` and `vif-*.out.gz`, and `scripts/vif-unpack-probe`
repeats every measurement; `--offline` compares the emulator with the saved answers.

## How it's measured

`scripts/vif-unpack-probe` makes packets: the codes that set up an UNPACK (STCYCL, STMOD, STMASK,
STROW, STCOL, BASE and OFFSET), then the UNPACK and random data, at random over every format,
signedness, cycle, mode and mask, with and without TOPS. In every packet the UNPACK's code is the
first word of a quadword, so its data starts in the second. `tests/hardware/vif_unpack_probe.c`
resets VIF1, fills VU1's data memory with a pattern, sends a packet through DMA channel 1 in
normal mode, and sends back the memory and every VIF1 register. The emulator runs the same program
after its BIOS. ITOP and TOP aren't compared: only MSCAL sets them, so on a PS2 they keep what an
earlier program left, and a reset doesn't clear them.

A test can also be a DMA chain, which the probe starts on channel 1 in chain mode with TIE set,
relocating the tags' addresses to where the packet landed, and it sends back the channel's
registers afterwards too.

A test can also go through the MFIFO: the probe copies the packet to the scratchpad, points
D_RBOR and D_RBSR at a ring of 64 quadwords, sends the packet into the ring from a given place on
channel 8, and has channel 1 drain the chain from there, with D_CTRL's MFD set for VIF1.

The suites: `mfifo`, chains of CNT and REF tags through the MFIFO, from places that make them wrap
round the ring's end; `programs`, an MPG of small microprograms that log TOP and ITOP (with XTOP and XITOP)
to data memory each time they run, started by MSCAL, MSCNT and MSCALF among BASE, OFFSET, ITOP,
flushes and UNPACKs to TOPS; `chains`, every kind of tag, CALL and RET to three deep, IRQ with TIE, tags with no
data, and random chains of them; `formats`, every format both ways, the cycle 4 of 4; `cycles`,
CL and WL of every relation for a few formats, some masked; `modes`, every mode with masks and
TOPS; `fill`, filling behind every format; `codes`, the interrupt bit on codes of each kind,
MARK, MSKPATH3, DIRECT and DIRECTHL, and the flushes after MSCAL.

Another probe, `scripts/vif-probe`, measured what VIF1 takes of a DMA tag; see
[discoveries.md](discoveries.md).

## What's the same as the manual says

Every format's elements, signed and unsigned, skipping, masks choosing data, row, column or
protection field by field, offset and difference modes, and TOPS, for every format but V4-5.
The MFIFO: channel 8 filling the ring from the scratchpad, and channel 1 draining chains from it
across the ring's end, with REF tags reaching outside it. Starting VU1: the double buffer's TOPS flipping between BASE and BASE + OFFSET at each start, TOP
and ITOP as a program sees them, through MSCAL, MSCNT and MSCALF, and MPG.

## What isn't

### The interrupt bit

Any code with bit 31 set stalls VIF1 once the code is done, as the manual says, with STAT's VIS
and INT set and CODE holding the code, whether it's a NOP, STCYCL, ITOP, BASE, STROW or UNPACK,
except a MARK:

- **A MARK's interrupt bit raises the interrupt without stalling.** STAT shows INT, not VIS, and
  the codes after it run. The emulator had stalled.
- **Stalled, STAT's VPS reads 2,** decoding a code, not 0 as the emulator had it.
- **The FIFO's count leaves out two quadwords** besides the one being decoded: with 1 quadword
  behind the stall it reads 0, and with 11 it reads 9. That's only measured stalled at an
  interrupt.

A reset of VIF1 leaves MARK as it was, so each test sets its own first.

### A third CALL

Every tag does as the manual says, and so do the channel's registers afterwards, except a CALL
with both addresses already on the stack (ASP of 2). A PS2 stops the channel there without sending
the tag's data: CHCR keeps the CALL and an ASP of 2, TADR the tag's address, MADR its data's, and
QWC its count. The emulator had pushed a third address. Whether the stop flags the channel's
interrupt isn't measured.

### VIF0

The `vif0` suite runs packets through VIF0, its DMA channel 0 and VU0, as games use it: Tekken
Tag Tournament sends thousands of chains a second there, started with TTE, of CNTs carrying
codes in their tags and an empty END, and their data MPGs, STCYCL, STMASK and STMOD. The
probe sends VU0's code memory back for MPG, and its data memory otherwise.

- STCYCL, STMASK, STMOD, ITOP, MARK, MPG and FLUSHE do as on VIF1, and so do the chains with
  TTE: CNT's tag gives VIF0 its two codes, and the empty END its own. UNPACK, which no game
  measured sends to VIF0, writes VU0's data memory as on VIF1. MPG past the end of VU0's 4 KB
  of code memory wraps to its start.
- **VIF1's own codes stop VIF0 with ER1.** OFFSET, BASE, MSKPATH3, FLUSH, FLUSHA, DIRECT and
  DIRECTHL each leave STAT at 0x2002, ER1 and decoding, CODE holding the code, and nothing after
  it runs; no interrupt is raised. The emulator had run them, and kept a BASE, OFFSET and TOPS
  for VIF0 that it hasn't got, which a PS2 reads as 0. Now they stall it; cancelling goes on
  after the code. What ERR's ME1 does to this isn't measured: the emulator lets the code pass.
- **A reset leaves CYCLE, MODE, MASK, ROW and COL as they were**, on VIF0 as on VIF1; the
  console's VIF0 holds leftover ROW and COL from before. Each test after the first sets them.
- **CHCR's DIR reads 1 on channel 0** whatever is written; Katamari Damacy starts VIF0 with it
  clear, and the transfer goes as usual (`vif0-programs`).

### The GIF's channel and the scratchpad's

`scripts/gif-packet-probe` holds the other channels games chain on to the console, through what
arrives. Its `gif-chains` suite sends GIF packets on the GIF's channel in chain mode, three
strips to a cell. Every kind of tag carries its data in order and skips what it should: CNT,
NEXT over a decoy, REF and REFE elsewhere, CALL to two deep with data on the CALL and the RET,
empty tags of every kind, a packet split across a CNT and a REF, and REF from the scratchpad.
With TIE, a tag's IRQ bit stops the chain once that tag's data has gone, an empty NEXT's straight
away; without TIE it runs on. With TTE the GIF draws the same, because the GIF's channel sends
no tag at all: `scripts/gif-dma-probe` reads GIF_STAT idle and the last packet's tag in GIF_TAG0
to 3 after a chain with TTE. (This page once said a tag's upper half reached the GIF as a GIFtag
of NLOOP 0. That draws the same, but leaves PATH3 inside a packet.)

Its `gif-scratchpad` suite chains into the scratchpad (SPR-to), then sends the scratchpad to
VRAM as an IMAGE and reads it back exactly. REF, REFE, CNT, NEXT, END and empty tags fill it as
they should, and the IRQ bit with TIE stops after its tag. **With TTE, SPR-to writes each tag's
whole quadword into the scratchpad ahead of its data,** the DMA tag in the lower half and what
was in the upper; the emulator had written only the data, and Tekken Tag Tournament's character
select screen drew empty grey panels for want of them. A normal transfer out of the
scratchpad (SPR-from) to memory, drawn from there, matches. So does the GIF draining the MFIFO (`gif-mfifo`), as Tekken Tag
Tournament has it: chains SPR-from puts in a 64-quadword ring, drawn from the ring's start and
from places where they wrap round its end.

### The fields a vector hasn't got

The manual leaves them undefined. A PS2 writes:

- **V2:** Z is X. W is Y, if Y is in the same 64 bits of the transfer as X; otherwise 0, which
  happens only for V2-32 starting in a word's second half of 64 bits.
- **V3:** W is the next element of the data, if that's in the same 64 bits of the transfer as the
  vector's Z; otherwise 0. So whether a V3's W is data depends on where in the transfer the vector
  falls: V3-32 vectors alternate, V3-16 vectors go yes, no, yes, yes, from the second word of a
  quadword.

Both fit the VIF holding its data 64 bits at a time, and reading what's left in the 64 bits it
has. Every one of 52 tests of every format now matches; the emulator had written 0 to all of
these.

### Filling

When WL is more than CL, the vectors written without data aren't the row: they're the data at
the next vector's start, not taken, decoded as a V2 of the same element size (the next element,
then the one after it if that's in the same 64 bits of the transfer, else 0, then those again),
broadcast for S formats, and for V4-5 the next pixel decoded. Masks and modes treat it as data.
The VIF waits for that data, so a filled vector whose look-ahead starts the next quadword waits
for it. This fits 209 of the 211 filled vectors of the fill suite, and every V4-5 one; the
emulator had written the row, and now fills so: the fill suite matches 50 of 52, cycles 37 of 40
and modes 39 of 56, the rest V4-5 under masks and modes and mode 3, below.

- **Two filled vectors don't fit:** both V3-32, CL 1 of WL 2, after the fifth vector read, where
  a PS2 writes the element before the next vector's start, and 0 for y, as if it hadn't got the
  next quadword; at the same place in other tests it had. Why, isn't known.
- **After an UNPACK's last data**, the look-ahead reaches what follows it. Within the quadword
  that's the next codes, which every test had as NOPs; past it, the emulator fills with 0,
  which isn't measured.

Only Gran Turismo 4 fills, among the games measured, with masks that choose the row for every
filled field, which hides this: no checkpoint picture changed.

### Mode 3

Mode 3 writes the data as it is, and keeps it in the row: each field the mask takes from the
data sets that field of the row, and so does a field the mask protects, though memory there is
left alone; a field the mask gives the row or the column leaves the row as it was. The emulator
had treated mode 3 as mode 0. No game measured uses it.

### V4-5 with masks and modes

V4-5's fields go in two halves, x with y and z with w: where the mask puts the row in x, y comes
out 0 whatever the data says, and the same for z and w; data or protection in x leaves y be.
(The column there isn't measured.) Offset mode adds nothing to V4-5, and difference mode keeps it
in the row as mode 3 does. No game measured uses V4-5.

With these, every test of every VIF suite matches but the two filled V3-32 vectors above.

### How fast the VIFs go, against the programs they start

The `vif-timing` suites send an UNPACK of A, an MSCAL of a program that waits N pairs and then
loads what A wrote, and an UNPACK of B to the same place behind it, on VIF0 and on VIF1; what
each load returns says whether B had landed by then. `vif-timing-2` keeps the packet's layout
fixed and moves only the MSCAL's start and K NOPs before B; `vif-timing-3` lands 24 vectors
behind it, loaded on 24 cycles in a row, for N from 0 to 80 and K from 0 to 7. Fitted to every
load (`build/vif-fit.py`, a cycle model of the DMA, the FIFO and the VIF):

- **A VIF takes a word a cycle.** B's vectors of three words land three cycles apart, and each
  NOP before them puts them a cycle later. The emulator had taken two a cycle.
- **The DMA fills the FIFO in bursts of 8 quadwords**, asked for when the FIFO has room for 8,
  the first arriving 32 cycles after, the rest one a bus cycle. VIF0's FIFO holds 8 quadwords,
  so it drains, then waits about 30 cycles every 8; VIF1's holds 16 and waits less.
- **A program starts 3 cycles after its MSCAL**, its first load ahead of an UNPACK sent behind
  it, which lands while a program that waits is still waiting.
- **VIF1's timing varies by a few cycles from run to run**, VIF0's hardly at all: the same test
  run twice may see a vector more or less.

The model gets 98.7% of VIF0's 4,398 loads and 96.7% of VIF1's. VIF1 now takes words as it
does: it works out its FIFO's deliveries itself, since the channel from the DMAC holds a
lookahead's worth between domains; before taking a word while its program runs, it runs VU1 up
to that word's time; and VU1 runs no further at once than VIF1's next burst. It gets 95.2% of
VIF1's loads, the rest within a few cycles: it takes a quadword at once where a PS2 takes it a
word at a time.

VIF0 went the same way, and got 97.8% of its loads and all of `vif0-programs`, but Katamari
Damacy then crashed on its "Sending things to Earth" screen. The game waits for VIF0's channel
to stop, then for VPU_STAT & 0x83 to clear, before it reads what VU0's program left in its
integer registers. `scripts/vpu-stat-probe` shows that VPU_STAT's bit 7 is set while VIF0
works through a transfer, and clears as VU0's busy bit sets after an MSCAL, so that wait covers
both. The emulator didn't have the bit: with VIF0 at its measured speed, the channel stopped
with an UNPACK and its MSCAL still in VIF0, VPU_STAT read 0, and the game read VU0's old results,
followed a float as a pointer and took a TLB miss into the kernel's debugger. With the bit, VIF0
goes at the measured speed too, and Katamari plays on. Unmeasured: other
formats than V3-32, where writing VU memory may be slower than reading the FIFO; the DMA's
bursts in chain mode and through the MFIFO; the FIFO's writes from the EE, which the model
times as the DMA's.

