# Findings

Every finding of the hardware pages, a line each, under the section that has it. Written by `scripts/hardware-index` from the pages themselves: don't edit it by hand. What isn't understood is in each page's "Open" list, and which findings were looked for elsewhere is in [README.md](README.md#what-was-looked-for-elsewhere).

324 findings in all.

## The EE

[ee-hardware.md](ee-hardware.md), 47 findings.

**[Identity and reset](ee-hardware.md#identity-and-reset)**
- PRId and FCR0 both read `0x2E20`
- CFC1 reads FCR0 by any register number from 0 to 15 and FCR31 by any from 16 to 31
- One ROM boots both CPUs
- The reset state runs a program from `kuseg` with an empty TLB
- The Reset exception's section is the better guide to reset values
- D_ENABLER doubles as the chip's identity

**[Instructions](ee-hardware.md#instructions)**
- An untaken branch still has a delay slot
- `MULT rd, rs, rt` writes rd too
- `LQ` and `SQ` can't be misaligned
- `PABSH` and `PABSW` saturate
- `PDIVBW` divides four words by one signed halfword
- Branches in each other's delay slots go by where they sit, not by what they are
- Two corners of that the rules don't give
- And such runs go by more than their place in a pair
- A branch on the FPU's condition sees a compare's result at once
- SA is a count of bytes, 0 to 15
- `PHMADH` and `PHMSBH` leave a by-product in HI and LO
- Small slips

**[Floating point](ee-hardware.md#floating-point)**
- An exponent of 255 is an ordinary number
- In `MADD` too, whatever the manual says
- `DIV.S` clamps without setting O or U
- `RSQRT.S` by zero takes the numerator's sign alone, and `SQRT.S` of −0 is +0
- Addition keeps one guard bit
- A sum that underflows keeps its fraction
- `MUL.S` isn't the exact product cut short
- With 1.0 first, which digits are negative decides it, without exception
- The multiplier adds its rows in groups, and a carry between groups can be lost

**[Memory](ee-hardware.md#memory)**
- The scratchpad's TLB entry breaks the page rules
- The BIOS's first stack is in the scratchpad
- The EE's accesses to a DMAC register wait for a scratchpad transfer to finish

**[Interrupts](ee-hardware.md#interrupts)**
- INT0, the INTC's, is Cause's IP2 (bit 10); INT1, the DMAC's, is IP3 (bit 11)
- An interrupt reaches the core late, and a poll sees what raised it

**[Count, and the clock](ee-hardware.md#count-and-the-clock)**
- Count advances every cycle, whatever the core is doing
- The timer interrupt comes before the instruction on whose cycle Count reaches Compare
- The BIOS measures the CPU's clock against H-blanks

**[The performance counters](ee-hardware.md#the-performance-counters)**
- PCCR keeps `0x800FFBFE`
- The registers go by the instruction's low bits
- A counter counts only in the modes its bits name
- What the events count
- *In the emulator

**[Registers no manual names](ee-hardware.md#registers-no-manual-names)**
- `KPUTCHAR`, `0x1000F180`
- `0x1A000000` to `0x1A000010`
- The rest, as the console reads them after the BIOS and ps2link

**[How long its work takes](ee-hardware.md#how-long-its-work-takes)**
- Issue and latency
- Memory
- Registers
- Mixed pairs, branches, and memory that doesn't block

## The vector units

[vu-hardware.md](vu-hardware.md), 44 findings.

**[The units](vu-hardware.md#the-units)**
- VU0 and VU1 differ in their memory and how they're fed
- VU0's data memory has a window onto VU1's registers
- A macro instruction is its microprogram form's upper instruction
- COP2 transfers with the I bit, and macro instructions, wait for VU0's microprogram
- VPU_STAT's bit 0 shows VU0 busy, and bit 7 VIF0 working

**[Arithmetic](vu-hardware.md#arithmetic)**
- The floats are the FPU's
- `OPMULA` and `OPMSUB` take their operands in opposite orders
- A `MADD`'s multiply reaches only the sticky flags
- A sum that underflows keeps its fraction, and a product can be a step low

**[When results become visible](vu-hardware.md#when-results-become-visible)**
- Flags

**[VU0](vu-hardware.md#vu0)**
- VU0 has no EFU
- A round costs on VU0 what it costs on VU1
- The EE's polling is in every such count, and it's tens of cycles

**[The control registers, by CFC2 and CTC2](vu-hardware.md#the-control-registers-by-cfc2-and-ctc2)**
- Registers 24 to 27 are 28 to 31
- A reset through FBRST clears that VU's two enable bits
- A forced break shows in VPU_STAT
- TPC changes when VU0 is reset or broken
- *In the emulator

**[Integer loads with several fields](vu-hardware.md#integer-loads-with-several-fields)**
- ORs the low halves of the x, y and z fields named
- Reads the address once

**[The EFU's results](vu-hardware.md#the-efus-results)**
- Sums are PS2 arithmetic, rounding toward zero
- ESIN is the manual's series
- Which operand of a product comes first shows, and the EFU's results say which
- EEXP is the manual's series with the one added before its last term
- Divisions and roots are the divider's
- EATAN is the manual's series, with π/4 a step lower, added before the last term
- What's left of EATAN

**[The divider](vu-hardware.md#the-divider)**
- It depends on the mantissas alone
- A quotient that's exact is given exactly
- Otherwise it's the quotient cut to 24 fraction bits, or one more in the last of them
- Which of the two is settled in the last few steps
- The EE's FPU has the same divider
- The final remainder runs from −0.92 to +0.91 of the divisor
- Its choice isn't a function of the remainder and the divisor
- Dividing by 1.5 shows it
- What 2026-12-02 added
- The first subtraction is exact
- A table on the two words' top bits is nearer than any thresholds on their sum
- No table of that kind was shown to be exact, or shown not to be
- The digit goes by the digit before as well
- A root is the root cut to 24 bits or one more
- The square root picks its digits the same way
- Two readings of why the last digit counts didn't hold
- What the emulator does

## The VIFs, the GIF and DMA

[vif-hardware.md](vif-hardware.md), 40 findings.

**[The registers](vif-hardware.md#the-registers)**
- The GIF's, VIF0's and VIF1's registers share one 4 KB page
- VPU_STAT's bit 7 shows VIF0 at work
- Reads of these registers are quick
- A loop that polls them can't sample finely if it keeps its samples in main memory

**[Chains](vif-hardware.md#chains)**
- A third CALL stops the channel
- A channel started again partway through a tag's data goes by CHCR's TAG as written
- Stopping a channel keeps its tag

**[The direction](vif-hardware.md#the-direction)**
- VIF1's channel can run backwards
- Channel 0's DIR reads 1

**[Tags with TTE](vif-hardware.md#tags-with-tte)**
- A VIF takes only the tag's upper half
- The GIF's channel sends no tag at all
- Into the scratchpad (SPR-to), each tag's whole quadword lands ahead of its data

**[The scratchpad's channels](vif-hardware.md#the-scratchpads-channels)**
- A scratchpad transfer holds the bus, and the EE's access to any DMAC register waits for it
- SADR keeps whole quadwords within the scratchpad, and these channels' MADR no top bit
- Interleave mode moves TQWC quadwords, then passes over SQWC of memory
- Channel 9's DIR reads 1
- The same for the channel feeding the MFIFO

**[The interrupt bit](vif-hardware.md#the-interrupt-bit)**
- A MARK's interrupt bit raises the interrupt without stalling
- Stalled, STAT's VPS reads 2
- The FIFO's count leaves out two quadwords

**[Filling](vif-hardware.md#filling)**
- A look-ahead that finds the FIFO empty doesn't wait: it fills from the last data read
- Whether it starves is a matter of time
- Slowed by more filled vectors, the VIF shows the DMA's bursts
- This and the load times don't agree in the emulator's model of the DMA
- After an UNPACK's last data
- A CL or a WL of 0
- NUM after an UNPACK with no data behind it
- An UNPACK that runs off the end of VU1's memory goes on from its start

**[VIF0](vif-hardware.md#vif0)**
- VIF1's own codes stop VIF0 with ER1
- A reset leaves CYCLE, MODE, MASK, ROW and COL as they were

**[How fast the VIFs go, against the programs they start](vif-hardware.md#how-fast-the-vifs-go-against-the-programs-they-start)**
- A VIF takes a word a cycle
- The DMA fills the FIFO in bursts of 8 quadwords
- A program starts 3 cycles after its MSCAL
- VIF1's timing varies by a few cycles from run to run

**[The GIF](vif-hardware.md#the-gif)**
- GIF_STAT's M3P, bit 1, is VIF1's MSKPATH3
- PATH3 stopped partway through an IMAGE packet holds the GIF
- GIF_CNT's upper field counts PATH3's quadwords since power on
- GIF_P3TAG holds PATH3's last tag's NLOOP and EOP
- A GIFtag's PRE sets PRIM only in PACKED mode
- The GIF's channel, and the scratchpad's

## The GS

[gs-hardware.md](gs-hardware.md), 82 findings.

**[Memory, registers and display](gs-hardware.md#memory-registers-and-display)**
- The manual's pixel storage tables are the specification
- In interlaced FRAME mode, each line of a buffer fills two lines of the picture
- A frame's length in lines is the sum of SYNCV's six fields
- The picture starts at DISPLAY's DY
- The GS's interrupt is a level, `CSR & ~IMR`, not an edge
- GS registers answer byte reads away from their base
- With LCM 0, the level of detail comes from Q even for UV coordinates

**[Gouraud colour](gs-hardware.md#gouraud-colour)**
- Blocks
- Where blocks start
- The gradient
- Two precisions
- The anchor
- The anchor's products are cut too
- Mirroring
- The result

**[Depth](gs-hardware.md#depth)**
- Groups of 4, on colour's start
- A chain through each group's third pixel
- Steps out from the anchor
- The gradients
- Differences in Z are taken from the triangle's third vertex
- Both differences under 2^16 in size: one product
- Either 2^16 or more: two products
- The setup reciprocal
- The depth test and the buffers
- With the depth test off, nothing writes Z
- With the frame in a Z format, the Z buffer is laid out as a colour buffer
- A PSMCT16 frame folds a 24- or 32-bit Z buffer

**[Texture coordinates on sprites](gs-hardware.md#texture-coordinates-on-sprites)**
- A gradient, then steps
- S and T on sprites

**[Bilinear filtering](gs-hardware.md#bilinear-filtering)**
- The second texel's wrap

**[Texture coordinates on triangles](gs-hardware.md#texture-coordinates-on-triangles)**
- U and V
- S, T and Q

**[S, T and Q](gs-hardware.md#s-t-and-q)**
- The last 8 bits of S's and T's mantissas are gone first
- One exponent for all three
- Q is made positive
- Across a triangle
- 1/Q is a line from a table
- U is S times that, cut toward zero
- The coordinate has 16 bits

**[Lines](gs-hardware.md#lines)**
- Coverage
- Colour

**[Mipmaps](gs-hardware.md#mipmaps)**
- The level of detail
- Only Q's exponent and the top 7 bits of its mantissa count
- The step is from a table, for the mantissa's 1/128 and L
- K and the exponent enter exactly
- The filters that read one level
- A triangle works it out once for each 4 pixels by 2 rows
- The column
- The row
- Bilinear filtering of a level under 8 texels across

**[Every setting games use, held to the console](gs-hardware.md#every-setting-games-use-held-to-the-console)**
- A 16-bit frame folds a 24- or 32-bit Z buffer

**[Other modes](gs-hardware.md#other-modes)**
- 24-bit frames and Z buffers
- Context 2
- REGION_CLAMP and REGION_REPEAT
- Frame masks and scanline masks
- Frames in PSMZ24 and PSMCT16S, and a PSMZ16S Z buffer

**[Antialiasing](gs-hardware.md#antialiasing)**
- Coverage is a distance across the minor axis, not an area
- Exactly on a centre
- Ends and corners
- A line spreads across its minor axis
- Coverage stands in for alpha before the alpha test
- With ABE, coverage replaces an alpha of exactly 0x80 on the edges, and nothing else
- The fringe is tested against Z but doesn't write it
- A line with AA1 writes no Z at all
- Points and sprites ignore AA1
- A triangle's fringe along a stepped edge
- The slope
- The line
- Pixels go in blocks of four columns and two rows
- One pixel of a block sits on the line; the rest are reckoned from it
- Coverage has eleven bits before its seven
- A pixel across is 2,047/2,048 of one
- Unless the edge's major extent is a power of two
- The other two kinds step their own ways
- The line is the edge's own where it crosses the opposite vertex's row
- The slope is dx/dy to a whole u, rounded by where the edge's outermost vertex is
- Nothing is short across
- A step across from the opposite vertex adds a little, by the edge's height alone
- A line's coverage, measured and not yet a rule

**[Z formats as textures, and formats that aren't](gs-hardware.md#z-formats-as-textures-and-formats-that-arent)**
- PSMZ32, PSMZ24, PSMZ16 and PSMZ16S read as textures
- Format 0x09 is sampled as PSMCT24
- A transfer in format 0x3F takes 32 bits of data a pixel and writes four

## The IPU

[ipu-hardware.md](ipu-hardware.md), 26 findings.

**[The manual, the tables and real software](ipu-hardware.md#the-manual-the-tables-and-real-software)**
- BDEC reads the coded block pattern from the stream
- Every command interrupts as it ends, and TOP reports busy during one
- RGB16's alpha bit marks translucent pixels
- The manual lists VDEC's codes with their exact results
- The tables are the standard's
- PS2SDK's `libmpeg` plays a stream through VDEC, BDEC, CSC and DMA unchanged

**[What's the same as the manual says](ipu-hardware.md#whats-the-same-as-the-manual-says)**
- DC differences
- CSC's weights
- The thresholds
- The stream's position

**[A block whose coefficients run past the 64th](ipu-hardware.md#a-block-whose-coefficients-run-past-the-64th)**
- The place is counted in 7 bits, and its carry is the next block
- Run on twice in one macroblock, and the IPU never finishes

**[The inverse DCT, and samples out of range](ipu-hardware.md#the-inverse-dct-and-samples-out-of-range)**
- A pass
- The columns go first
- The rows follow

**[A macroblock with no blocks coded](ipu-hardware.md#a-macroblock-with-no-blocks-coded)**
- MPEG-1 has no code for a pattern of 0, and a PS2 takes it as an error

**[IDEC](ipu-hardware.md#idec)**
- After IDEC, IPU_CTRL's CBP is 0x3F
- A few pixels differ

**[Channel 4 in chain mode, and resuming it](ipu-hardware.md#channel-4-in-chain-mode-and-resuming-it)**
- A CNT in flight started again as a REF
- CHCR's direction bit reads 1 on channel 4
- A CALL delivers nothing
- The channel stops at a CALL or a RET
- With nothing in the stream FDEC waits before it skips
- An emptied stream leaves one of its words showing

**[How channel 4 feeds the IPU](ipu-hardware.md#how-channel-4-feeds-the-ipu)**
- The next quadword is taken with 32 bits or fewer left
- The 8 stop at the end of a tag's data

## The IOP

[iop-hardware.md](iop-hardware.md), 50 findings.

**[The core](iop-hardware.md#the-core)**
- One ROM boots both CPUs
- An interrupt between a load and its delay slot must let the load land first

**[The core's timing](iop-hardware.md#the-cores-timing)**
- The multiplier stops early
- There's a data cache of 1 KB, with lines of 16 bytes
- The instruction cache holds about 8 KB
- A slow load stalls the pipeline at once
- A miss fills its line for about 10 cycles
- The ROM is slow uncached

**[Booting, and the SIF](iop-hardware.md#booting-and-the-sif)**
- The boot is a handshake through SMFLAG
- The IOP DMAC's `DMACINTEN` (`0x1F80157C`) starts at 1
- The SIF's details
- The EE's accesses to the IOP's register page, `0x1F80xxxx`, are dropped

**[Watching the IOP's software](iop-hardware.md#watching-the-iops-software)**
- `li $0, n` marks every import
- The IOP's console is a list of addresses

**[DMA](iop-hardware.md#dma)**
- A channel's `BCR` can be written as two halfwords
- There's a register block one past the twelve channels, at `0x1F801560`
- Channels with nothing behind them still have to finish

**[SIO2](iop-hardware.md#sio2)**
- A start bit outranks the reset bits in `CTRL`
- The status must be there as soon as the start bit is set
- The queue stops at the first empty slot
- A command has a send length at bit 8 and a receive length at bit 18
- `RECV1` has a bit for each command
- `RECV3` holds the transfer's length, received, in its high half
- A port with nothing in it still answers
- The port settings are the drivers'

**[The memory card](iop-hardware.md#the-memory-card)**
- A card answers nothing until it's authenticated
- A transfer must be exactly as long as the reply
- MCMAN sets the terminator to 0x5A
- MagicGate

**[The CDVD](iop-hardware.md#the-cdvd)**
- The S status's bit 6 means *no* result

**[The drive controller's S commands](iop-hardware.md#the-drive-controllers-s-commands)**
- The console's settings

**[Booting a disc](iop-hardware.md#booting-a-disc)**
- A disc's key spells out its boot program
- The drive decodes the PS2 logo as it reads it
- On a DVD, the path table is at sector 257

**[Reading the disc](iop-hardware.md#reading-the-disc)**
- Any read takes at least 1.1 ms
- The drive holds a window of 64 sectors
- The window moves forward 32 sectors at a time
- Off a block's start, streaming is a quarter as fast
- A read as long as the window misses each time
- A seek takes longer the farther it goes
- The first read after the drive stops
- Changing the spindle speed

**[Reading as a game does](iop-hardware.md#reading-as-a-game-does)**
- A sector's header is ECMA-267's
- Streaming pauses every 64 sectors, by the speed byte
- 64-sector reads are slower than at the BIOS's speed
- Changing speed costs a seek

**[The table of contents, and the drive's other commands](iop-hardware.md#the-table-of-contents-and-the-drives-other-commands)**
- A DVD's table of contents is PCSX2's layout, with an EDC
- A seek on its own takes 45 ms less than a read's
- A pause takes 2 to 3 ms when the drive is already paused
- A stop takes 890 ms and leaves the drive status at 0

## The SPU2

[spu2-hardware.md](spu2-hardware.md), 35 findings.

**[Status and attributes](spu2-hardware.md#status-and-attributes)**
- After enabling a core, a driver wants `STATX & 0x7FF` to be zero
- Before a transfer, it waits for `STATX` bit 10 to clear
- In its DMA callback, it waits for `STATX` bit 7 to rise

**[The envelope](spu2-hardware.md#the-envelope)**
- An exponential decrease rounds its step down
- Each phase waits a whole period before its first step
- An exponential attack past 0x6000 slows as two more of shift
- A release can overshoot 0

**[Key on and key off](spu2-hardware.md#key-on-and-key-off)**
- They take effect on the next even sample
- Keyed on, a voice fetches for six samples before it plays

**[Where a voice reads, and its flags](spu2-hardware.md#where-a-voice-reads-and-its-flags)**
- NAX is where the voice fetches next
- The voice reads a halfword a sample after NAX moves to it
- A block's flags take effect as the voice fetches past its end
- An end without repeat mutes the voice and jumps to the loop address too
- A voice never stops

**[Decoding](spu2-hardware.md#decoding)**
- Prediction rounds down
- The interpolation sums its four products before shifting by 15
- What's heard runs ahead of the fetching
- A handful of samples come out one higher on the PS2

**[Mixing](spu2-hardware.md#mixing)**
- Attribute bit 14 gates only the voices
- A core plays its input buffer even without AutoDMA
- Volumes round down

**[Reverb](spu2-hardware.md#reverb)**
- The rate is halved and doubled again through 39-tap filters
- The reverb always runs, and is always heard
- The effect volume is a plain 16-bit volume
- The formulas are PCSX2's

**[The IRQ](spu2-hardware.md#the-irq)**
- A voice reads a halfword a sample after NAX moves to it
- Any voice raises it
- A data port write raises it at the address written and the one after
- The reverb raises it as it writes its work area, never as it reads
- The flag stays until bit 6 is cleared
- Bit 4 of 0x7C2 comes and goes

**[AutoDMA](spu2-hardware.md#autodma)**
- A block goes in each time the core finishes playing half its buffer
- The core plays from the same position as without AutoDMA
- What's played stays in the buffer
- With the transfer address left at 0x2400
