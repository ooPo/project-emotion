# The IOP's hardware, measured

What a real PlayStation 2's IOP-side hardware does, measured by an IOP module that runs tests and
writes what it finds back to `host:`: so far the pad and the memory card, through SIO2, the
CDVD's drive controller and its reads, and the IOP's own timing. The same probe measured the SPU2, written up in
[spu2-hardware.md](spu2-hardware.md). It's written for anyone emulating these parts, or driving
them directly, who needs more than the documentation says.

Everything here was measured on one console, a networked PS2 running ps2link, with an official
DualShock 2 in the first port, untouched, a formatted 8 MB memory card in the first slot, and a
single-layer PS2 DVD in the drive, a demo of Final Fantasy XII of 604,880 sectors. Its BIOS is
v1.10 for America (`rom0:ROMVER` reads `0110AC20000727`). The
data is in `tests/hardware/results`, as `iop-*.in.gz` and `iop-*.out.gz`, and `scripts/iop-probe`
repeats every measurement; `--offline` compares the emulator with the saved answers.

## How it's measured

`scripts/iop-probe` builds two programs in the ps2dev image: an IOP module,
`tests/hardware/iop/iop_probe.c`, and a small EE program, `iop_probe_loader.c`, which loads the
BIOS's SIO2MAN and then the module from `host:` with `SifLoadModule`. The module reads its tests
from `host:probe.in`, runs them in its start function, writes `host:probe.out`, and unloads
itself. The emulator runs the same pair after its BIOS, with `--host` serving the same files, so
the BIOS's own module loader and SIO2MAN run on the emulated IOP.

The pad suite is a list of SIO2 transfers, each 21 bytes, the longest a DualShock 2 answers, made
through SIO2MAN's `sio2_transfer` with the port settings the BIOS's PADMAN uses. The probe records
SIO2MAN's copies of RECV1, RECV2 and RECV3 and every byte back. It walks the pad from whatever
state it was in to digital mode, through config mode's queries, to analog with pressures, sends
config commands outside config mode and commands no driver sends, reads a port with no pad, and
puts the pad back in digital mode.

The port settings came from the console too: a first attempt with values from memory got no
answer at all. The fix was to start PADMAN through libpad, let it talk to the pad, and read
SIO2's registers back: SEND1 is 0xFFC00505 and SEND2 0x00020014 for the pad's port, and each
transfer's SEND3 is the port, 0x40, and the length out and in, at bits 8 and 18.

## What's the same as the emulator had it

Every reply in config mode: the model (0x45, a DualShock 2, saying whether it's analog), the act
and comb tables (0x46 and 0x47), the modes (0x4C), the mask (0x41), setting the mode (0x44),
mapping the motors (0x4D, six 0xFF), enabling pressures (0x4F), and the pressure buttons' VREF
(0x40, `00 00 02 00 00 5A`). The last two were from documentation, for Gran Turismo 4's pad
driver, and are now measured. Reads in digital, analog and pressure modes, with the pressures of
untouched buttons all 0.

## What isn't

### How many bytes the pad answers

A pad answers as many bytes as its reply has, and no more: 5 for a read in digital mode, 9 in
analog mode, 21 with pressures, and 9 for anything in config mode. Past them, the line rests at
0xFF. A transfer longer than the reply sets the command's bit in RECV1, as a missing device does
(0x1D100 for the first command), so RECV1 reads 0x1100 only when every command was answered in
full. The emulator had answered every byte, with 0 past the reply, and never flagged a short one.

### Config commands outside config mode

Outside config mode, a config command gets the pad's mode byte back and nothing more: `FF 41 FF`.
The emulator had answered with config mode's byte, 0xF3, and 0x5A.

### Commands no driver sends

In config mode, 0x48 answers `00 00 00 00 01 00`, and 0x4E answers as 0x41 does, with the
pressure mask. 0x49, 0x4A and 0x4B answer zeros.

## The memory card

The card suite uses only commands that read: a probe (0x11), the card's specs (0x26), its
terminator, asked for (0x28) and set (0x27), changed and put back, the read address (0x23), page
0 read in four pieces of 128 bytes and its 16 bytes of ECC (0x43), and the end of a read (0x81).
Nothing writes, erases or authenticates. The data a read returns is blanked before it's saved or
compared, and its checksum replaced with whether it was right, so no save is kept, of the
console's card or of the formatted card the emulator gets.

Three things about real cards decide how a probe must treat them:

- **A card answers nothing until it's authenticated.** After it's inserted, a card ignores every
  command but MagicGate's, until the BIOS's MCMAN has authenticated it. So the loader has MCMAN
  look at both slots first, through libmc. MCMAN uses SEND1 0xFFC00505 and SEND2 0x000201F4.
- **A transfer must be exactly as long as the reply.** One that stops short leaves the card in the
  middle of the command, and it answers nothing after that until it's reinserted. The replies are
  the command's bytes, then the acknowledge (0x2B), then any data and its checksum, then the
  terminator: a probe is 4 bytes, the specs 13, a read address 9, a read 6 more than its data.
- **MCMAN sets the terminator to 0x5A.** A card starts at 0x55; the suite leaves it at 0x5A.

The specs are 512-byte pages, 16 to a block, 16384 pages, as the emulator had them. What it had
wrong:

- **While the command's bytes go out,** the card answers 0xFF; the emulator gave 0.
- **Asking for the terminator** answers `FF FF 2B term term`, the acknowledge straight after the
  command; the emulator lost the acknowledge under the terminator.
- **Setting the terminator** ends its reply with the new one; the emulator used the old one.

## The drive controller

The drive suite sends the CDVD's S commands that only read, through its registers as CDVDMAN does,
with interrupts off: the drive controller's version (0x03 with 0x00), the clock (0x08), the model
(0x17), the question about DVDs CDVDMAN asks at boot (0x15), and the console's settings, opened
for reading, a block read and closed (0x40, 0x41, 0x43). Every command finishes, with the status
register's bits before and after and the number of result bytes as the emulator gives them.

The values are the console's own, and this one is another model than the emulator's BIOS, so they
aren't compared: its controller is version 1.2.4 (`01 02 04 00`), against the emulator's
`03 06 02 00`; its model is `SCPH-300`, where the emulator answers zeros; and it answers 0 to
0x15, the emulator 5. The clock and the settings differ by their nature.

Two more every game sends match exactly, results included: 0x05, which clears the sticky status
register (0x0B, 0x1E before it here, with a disc in the drive) and answers 0, and 0x1B, which
cancels a power-off and answers 0. The commands from 0x80 to 0x88, and 0x8F, which games send too,
are MagicGate's authentication of memory cards; they're left alone, as they'd talk to the card
in the console and are copy protection.

## Boot certification

Started through ps2link, the console's drive never said it was ready, so every read failed:
`sceCdRead` returned 0, `sceCdDiskReady(1)` said not ready (6) however long it was given, and
`sceCdInit`, which waits for the drive without limit, hung the console. The drive itself was well:
spinning, paused (0x0A), and knowing the disc for a PS2 DVD (0x14). Its N status register read
0x0A and never set 0x40, the ready bit every N command waits for. A break didn't change it, nor
did opening and closing the tray, and a standby written straight to it was busy for a millisecond
and then refused (CDVDMAN's error 0x13, not ready).

What it was waiting for is boot certification: S command 0x1A, with four bytes from
`rom0:ROMVER`, the version's two numbers and the region and type letters (1, 10, `A`, `C` here).
The browser sends it at power-on; booting into ps2link skipped it. After it the N status reads
0x4A, ready, and stays so until the console is turned off. The command answers 0 on this console,
though it worked; the emulator answers 1. The disc suite certifies first, so it works however the
console was started.

## Reading the disc

The disc suite reads through CDVDMAN's `sceCdRead` and times each read from the call until
`sceCdSync` says it's done, polling without sleeping, in the IOP's clock. It keeps an FNV-1a hash
of each read, never the sectors, and every hash matches the ISO the emulator reads. CDVDMAN sends
a read of up to 64 sectors to the drive as one N command, so up to there these are the drive's
own times. They repeat from run to run within a few percent, except where a seek's start differs.
More experiments, not in the suite, read with pauses between, at other sizes and alignments.

A PS2 answers like this, at the maximum spindle speed:

- **Any read takes at least 1.1 ms.** A sector read again, or the next one after the last read,
  takes 1.05 to 1.2 ms; 4 sectors take 1.3, 8 take 1.5, 16 from the drive's buffer 2.0, 32 3.3,
  48 4.4: about 1 ms for the command and 0.06 ms a sector for the transfer.
- **The drive holds a window of 64 sectors,** four 16-sector ECC blocks, from the block where a
  read began after a seek. Right after a 16-sector read, the window's other three blocks read in
  2 ms, paused or not; the block after them misses, as a seek does. Reading back into a block
  already read misses too, though the same read again doesn't.
- **The window moves forward 32 sectors at a time.** A read starting in the window's second half
  moves it on by 32 sectors: after reading the second block's start, the fifth still misses;
  after reading the third's, the fifth and sixth are there.
- **In order, the drive reads on through the window at a rate that grows towards the disc's
  outside,** as a disc turning at a constant speed would. In runs of 16-sector reads each
  starting on a block, a read takes about 2 ms while the drive keeps ahead, with a pause of 12 to
  17 ms every 8 to 20 reads. Over 4 MB that's 8.4 MB/s near the inside (sector 20,000), 10.6 at
  the middle (300,000) and 13.3 near the outside (580,000). This disc fills only the inside of a
  DVD, so those are radii of about 24.5, 30.7 and 35.8 mm, and the rate is close to 0.35 MB/s for
  each millimetre.
- **Off a block's start, streaming is a quarter as fast.** The same runs starting even one
  sector into a block pause for 31 to 37 ms every third read or so, wherever the start is: 2.4
  MB/s at the middle. Runs of 8 sectors don't, at any start; runs of 32 starting a sector in
  pause every third read for 20 ms.
- **A read as long as the window misses each time.** Runs of 64-sector reads take 57 ms each,
  starting on a block or not, so a long `sceCdRead`, which CDVDMAN breaks into reads of 64 sectors
  starting on blocks, goes at 2.4 MB/s: 256 sectors take 195 ms near the outside, 206 in the
  middle and 240 near the inside. Reads of 128, 96 and 80 sectors take 115, 79 and 61 ms.
- **A seek takes longer the farther it goes:** 47 ms for 64 sectors; about 74 from 256 to 1,024;
  88 for 4,096; 110 for 16,384; 133 for 65,536; 169 for 262,144; and 201 for 504,003, most of
  the disc. Going back costs about the same as going out. A miss just past the window costs 50
  to 80 ms.
- **The first read after the drive stops** takes 1.5 to 1.6 s, the spin up. Between runs the
  drive stops, and `sceCdStandby` then answers 0, as if refused, and the drive stays stopped
  until the read.
- **Changing the spindle speed** costs a seek of 100 to 450 ms. At x1 (spindle setting 2),
  16 sectors took 17 to 146 ms; at the others, 9 to 10 ms.

## Reading as a game does

The BIOS's CDVDMAN, which the probe runs under, reads a DVD with N command 0x06, as if it were a
CD. A game brings a newer CDVDMAN, which reads with 0x08 instead: whole 2064-byte sectors, at
most 64 at a time and never across a 16-sector block's end past the first, with a speed byte
that the census finds games set to 0x02 (spindle control 0, maximum or streaming) or 0x83
(nominal). The ps2sdk's CDVDMAN, a reimplementation of Sony's, has the mapping. The BIOS's
CDVDMAN's export 63, which is `sceCdRV` in later ones, isn't here: in the emulator it returned
a running count and read nothing, so it never ran on the console.

So the `dvd` suite writes the command straight to the drive: the parameters, 0x8C to register
0x06 for 2064-byte sectors, DMA channel 3 in blocks of 12 words, and 0x08. The CDVD's interrupt
and the channel's are masked meanwhile and cleared after, so that the BIOS's CDVDMAN never sees
a command it didn't send. The console kept going through two runs. Each read's data is hashed,
and the first and last sectors' 12-byte headers and 4-byte EDCs, which hold none of it, kept.

- **A sector's header is ECMA-267's.** Its ID is a byte of flags, 0 for this single-layer disc,
  then the sector number plus 0x30000 in three bytes. Then the IED, the ID's two-byte
  Reed-Solomon check over GF(2^8) (field polynomial x^8 + x^4 + x^3 + x^2 + 1, code (x + 1)(x +
  a)), then six bytes of copyright management, all 0. After the 2048 bytes of data comes the
  EDC, a CRC over everything before it, with the polynomial x^32 + x^31 + x^4 + 1, from 0, most
  significant bit first. Every header and EDC read matches these. The emulator had PCSX2's
  flags byte of 0x20, and zeros for the IED and the EDC. 0x20 is the flag for a reflectivity of
  40% or less, which a dual-layer disc has, so the emulator keeps it for those, unmeasured.
- **Streaming pauses every 64 sectors, by the speed byte.** Runs of 16-sector reads in order
  after a one-sector seek take about 1.7 ms each, except the first, 5 to 10 ms, as the window
  fills, and every fourth from the third: the read of sectors 48 to 63 past the seek, then 112
  to 127, then 176 to 191. Those wait, very nearly the same in both runs:

  | Speed | Inside (20,000) | Middle (302,432) | Outside (600,784) |
  |---|---|---|---|
  | 0x02 | 39 to 65 ms, then 13 to 18 | 42 to 44, then 24 to 26 | 57 to 58, then 38 |
  | 0x83 | 38, then 14 to 17 | 31, then 5.5 | 30, then none |

  At 0x83 that's 7 MB/s near the inside and 12 in the middle, and streaming outruns the reads
  further out. At 0x02 it's slower farther out: 6.5, 4.2 and 3 MB/s. The emulator streams these
  at 2 ms a read.
- **64-sector reads are slower than at the BIOS's speed:** after a seek of 2,048 sectors back,
  117 to 120 ms at the inside and 127 to 130 in the middle, at both speeds, and the next 64 in
  69 to 75 ms, where 0x06 took 57. The emulator gives 86 and 59.
- **Changing speed costs a seek:** 100 ms to 0x02 and 205 ms to 0x83 here. Seeks themselves
  take about what they did with 0x06.

## The table of contents, and the drive's other commands

The `toc` suite reads the table of contents through CDVDMAN's `sceCdGetToc`, N command 0x09,
three times, and times seeks (0x05), pauses (0x04), stops (0x03) and standbys through CDVDMAN,
with the drive's status before and after.

- **A DVD's table of contents is PCSX2's layout, with an EDC.** Of its 2064 bytes, the first
  2060 match PCSX2's, the physical format information with the first layer's last sector, and
  the last four are an EDC over them, as a sector's is. The emulator had 0 there. It takes 1.5 to
  1.7 s when the drive has to spin up first, and 144 ms when it doesn't.
- **A seek on its own takes 45 ms less than a read's,** and 8.5 ms at least: 8.5 ms for 15
  sectors, 23 for 983, 126 for 300,000. The drive is left there with nothing read, so the read
  that follows still takes 50 to 70 ms, the shortest seek. The emulator had seeks done at once,
  and the drive not moved.
- **A pause takes 2 to 3 ms when the drive is already paused.** Status 0x0A after.
- **A stop takes 890 ms and leaves the drive status at 0.** What comes next spins the drive up:
  a pause 1.5 s, a table of contents 1.5 s. A read of the last sector read before the stop,
  though, comes back in 1.3 ms. A standby from paused takes 300 ms. The emulator keeps the status
  at 0x0A and doesn't stop; no game measured sends a stop or a standby, so it's left so.

## How the emulator times a DVD's reads

`src/iop/dvd_timing.cpp` models the window: after a seek it holds the 64 sectors from the read's
block; a read that starts in it waits for its sectors as the drive reads on at the rate for its
radius, and moves it forward 32 sectors at a time; anything else seeks, by the measured curve,
taking at least 55 ms; and each read costs the command's 1 ms and 0.06 ms a sector. The rate
stays between the measured radii's, as nothing outside them is measured, and a dual-layer disc's
second layer runs back from the outside. A seek command moves the drive by the same curve, 45 ms
quicker, leaving nothing read. It applies to DVDs, whichever read command CDVDMAN uses
(the emulated BIOS reads this disc with 0x06, a CD read); CDs keep a fixed 0.54 ms.

The disc suite scores each read's time: 84 of its 108 are within a quarter of the console's, or
2 ms. The rest are what the model leaves out:

- the spin up, and the drive stopping when it's left alone, after a time not yet measured;
- changing the spindle speed;
- streaming from partway into a block, whose pauses fit no rule found yet;
- the window filling after a seek: a read just past a single sector that seeked takes 5 to 9 ms
  more, where the model has the window there at once;
- the occasional pauses while streaming on blocks, which the model spreads out as a steady rate.

Nor does the emulator require boot certification before reads; the BIOS's browser certifies at
boot anyway.

With these times a game loads as late as on a console: the system check's DVD loads its program
0.35 s later than before, and Final Fantasy X's recipe, whose presses were timed against reads
of 0.54 ms, lands on other screens and stalls at a memory card prompt. The game recipes, the
census and the benchmark ran with a flag that brought back the fixed time until their presses
were turned into steps that wait for what the game does; since 2026-11-20 every run reads as a
console does.

## The IOP's own timing

`scripts/iop-timing` times the IOP's core: `tests/hardware/iop_timing/iop_timing.c`, an IOP module
that `iop_timing_loader.c` loads from `host:`, runs loops of one instruction or a short group,
written 16 times, against a 32-bit timer counting the IOP's clock (36.864 MHz, an eighth of the
EE's), each the fastest of 8 runs with interrupts off. The timer is the kernel's TIMRMAN's, asked
for with `AllocHardTimer(SYSCLOCK, 32, 1)`; it handed out the one at `0x1F801490`. The answers are
in `tests/hardware/results/iop-timing.out.gz`. Every figure here is in IOP cycles, with the loop's
own three instructions taken off; most come out whole.

| What | Cycles |
|---|---|
| ALU work, chained or not; COP0 reads; branches, taken or not; JAL and JR | 1 each, no penalty for a taken branch |
| MULT, then MFLO at once | 8 the pair when MULT's first operand (rs) is within −2,048 to 2,047; 11 within −2^20 to 2^20 − 1; 15 otherwise. The second operand doesn't matter |
| MULTU, then MFLO | the same, with rs taken unsigned: below 0x800, below 0x100000, the rest |
| DIV or DIVU, then MFLO | 38, whatever the operands |
| MULT with 8 instructions before MFLO; MULT after MULT | no wait |
| Loads, KSEG0, repeated from one address | 1 |
| Loads, KSEG0, a chain round a ring of up to 1 KB | 2 a load and its delay slot: no wait |
| Loads, KSEG0, a chain round a bigger ring, a word every 4 bytes | 4 a load and its delay slot |
| Loads, KSEG0, a chain a word every 8 bytes / every 16 or more | 6.03 / 9.78 |
| Loads, KSEG1 (uncached), repeated or chained | 7 a load; 8 a chained load and its slot |
| Loads and stores, the scratchpad at `0x1F800000` | 1 |
| Stores to main memory, KSEG0 or KSEG1, back to back | 2 each; two stores followed by four ALU instructions don't wait |
| Register reads: INTC, the DMAC's DPCR, a timer, SIO2 | 4.94 |
| Register reads: the CDVD's N status / the SIF's SMFLG / the SPU2's ATTR | 6.94 / 7.94 / 38.44 |
| Straight-line code up to 2,048 instructions, called again and again | 1.01 to 1.05 an instruction |
| The same, 2,560 / 3,072 / 3,584 / 4,096 instructions | 1.52 / 1.83 / 2.00 / 2.08 |
| Code fetched through KSEG1 | 6.06 an instruction |
| A load that misses the data cache, a line on from the last, then three instructions that don't use it / the third using it / a load from the same line | 8.84 / 10.04 / 12 the group of four |
| Loads from the BIOS ROM through KSEG1 / KSEG0 | 34.13 back to back / 1.19: KSEG0's are cached |
| A call through a register to a function in the ROM that only returns (`jr $ra`, `nop`), through KSEG1 / KSEG0 | 68 / 4 the call: 33 for each instruction fetched from the ROM uncached |

What that says:

- **The multiplier stops early** by the size of rs alone, as the PlayStation's R3000A is known to:
  MFLO waits 6, 9 or 13 cycles after MULT issues, and 36 after DIV. A second MULT doesn't wait for
  the first.
- **There's a data cache of 1 KB, with lines of 16 bytes**, on main memory through KSEG0: loads
  round a ring of 1 KB never wait, and from 2 KB every new line costs about 8 cycles, once every
  four words when they're read in order. Stores go through to memory, two cycles each, through a
  buffer that holds at least two. It's beside the scratchpad, which answers in a cycle too.
- **The instruction cache holds about 8 KB**: runs of 2,048 instructions stay in it, and longer
  ones miss more the longer they are, as a direct-mapped cache does, until 4,096 miss throughout,
  at about 4.3 cycles a line of four instructions.
- **A slow load stalls the pipeline at once**, but its last cycle overlaps the next instruction
  when that doesn't need it: an INTC read followed by three independent instructions costs 2.94
  cycles more than they do, against 4 when the third uses it or another load follows. An
  uncached load is the same with 4.87 and 6.
- **A miss fills its line for about 10 cycles**: its own word comes as an uncached load's does,
  after 6, but another load, even from the same line, waits for the whole line.

`src/iop/iop_timing.h` charges all of this in both machines, and `scripts/iop-timing` gives the
console's figures to within 10% everywhere but one: a miss followed only by work that doesn't
need it, 2.53 an instruction against 2.26, as the fill's 10 cycles are fitted to the chains of
loads, which run within 2%. Taken without measuring: both caches direct-mapped, the instruction
cache's lines 16 bytes as the data cache's are, the ROM's lines when they're cached, and stores to
registers as main memory's.

The IOP boots from the ROM through KSEG1, so at 33 cycles an instruction its boot takes the
console's time now, and everything after it starts later: the BIOS menu reaches `rom1:DVDID` 1.5 s
in where it had taken 0.7 s, and the disc boots load their programs 1.65 s later. With it, the SIF's round trips from the EE (`scripts/sif-probe`)
come within 5% of the console's: the command 6,006 cycles against 5,738 and an RPC 19,024 against
18,330, where they had been 15% to 30% short, and the mailbox 246 against 284, where it had been
134.

## Not compared

- **The sticks.** An untouched DualShock 2's sticks rest a little off centre (0x86, 0x7A, 0x73
  and 0x84 on this one), so an analog reply's four stick bytes aren't compared.
- **RECV3.** It reads 0x150000 after these 21-byte transfers, and 0x30000 after PADMAN's of 5,
  by no rule found yet. The emulator gives 0.
