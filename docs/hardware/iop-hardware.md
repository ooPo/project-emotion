# The IOP

What a PlayStation 2's IOP side does: its core, its boot and the SIF to the EE, its DMA, SIO2 with
the pad and the memory card behind it, and the CDVD. The SPU2, also on the IOP's bus, has its own
write-up, [spu2-hardware.md](spu2-hardware.md). It's written for anyone emulating these parts, or
driving them directly, who needs more than the documentation says, and it's the one place this
project keeps what it knows about them: [discoveries.md](../discoveries.md) only tells the story of
the surprises, and links here.

Each fact says how it's known:

- **Measured:** on a console, by a probe whose answers are kept in `tests/hardware/results`.
- **Observed:** in the BIOS's code, or in what the BIOS does on the emulator. That shows only what
  the BIOS needs, not that a console does it.
- **Inferred:** reasoned from what software tests for.
- **Unverified:** taken from memory of other emulators, and good enough for the BIOS and games so
  far.

What the emulator does with each of these is kept apart, at the end, under
["In the emulator"](#in-the-emulator).

## The console, and how it's measured

Everything measured here was measured on one console, a SCPH-30001 ([which one, exactly](README.md#the-console)), a networked PS2 running ps2link, with an
official DualShock 2 in the first port, untouched, a formatted 8 MB memory card in the first slot,
and a single-layer PS2 DVD in the drive, a demo of Final Fantasy XII of 604,880 sectors. Its BIOS
is v1.10 for America (`rom0:ROMVER` reads `0110AC20000727`).

Three scripts measure it, each running the same programs on the console and on the emulator's
reference, and comparing:

- **`scripts/iop-probe`** builds an IOP module, `tests/hardware/iop/iop_probe.c`, and a small EE
  program, `iop_probe_loader.c`, which loads the BIOS's SIO2MAN and then the module from `host:`
  with `SifLoadModule`. The module reads its tests from `host:probe.in`, runs them in its start
  function, writes `host:probe.out`, and unloads itself. The emulator runs the same pair after its
  BIOS, with `--host` serving the same files, so the BIOS's own module loader and SIO2MAN run on
  the emulated IOP. Its answers are `iop-*.in.gz` and `iop-*.out.gz`, and `--offline` compares the
  emulator with them. It has suites for the pad, the memory card, the drive's S commands, the
  disc's reads, DVD reads as games make them, the table of contents, and the SPU2.
- **`scripts/iop-timing`** times the core (see [its timing](#the-cores-timing)).
- **`scripts/sif-probe`** times round trips from the EE (see [the SIF](#round-trips-from-the-ee)).

## The core

The IOP is the PlayStation's R3000A, with a clock of 36.864 MHz, an eighth of the EE's.

- **One ROM boots both CPUs.** *Observed.* The EE and the IOP both start at `0xBFC00000` and read
  `PRId` first to find out which they are. A bare R3000 core started at the reset vector, with
  only `PRId` set differently, went down the IOP's path with no other help.
- **An interrupt between a load and its delay slot must let the load land first.** *Inferred.*
  Otherwise the handler saves the stale register and restores it on return, losing the load.

### The core's timing

*Measured* by `scripts/iop-timing`: `tests/hardware/iop_timing/iop_timing.c`, an IOP module that
`iop_timing_loader.c` loads from `host:`, runs loops of one instruction or a short group, written
16 times, against a 32-bit timer counting the IOP's clock, each the fastest of 8 runs with
interrupts off. The timer is the kernel's TIMRMAN's, asked for with
`AllocHardTimer(SYSCLOCK, 32, 1)`; it handed out the one at `0x1F801490`. The answers are in
`tests/hardware/results/iop-timing.out.gz`. Every figure here is in IOP cycles, with the loop's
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
  buffer that holds at least two. It's beside the scratchpad, which answers in a cycle too. The
  IOP is usually described as having only the scratchpad where the PlayStation's data cache would
  be.
- **The instruction cache holds about 8 KB**, not the PlayStation's 4: runs of 2,048 instructions
  stay in it, and longer ones miss more the longer they are, as a direct-mapped cache does, until
  4,096 miss throughout, at about 4.3 cycles a line of four instructions.
- **A slow load stalls the pipeline at once**, but its last cycle overlaps the next instruction
  when that doesn't need it: an INTC read followed by three independent instructions costs 2.94
  cycles more than they do, against 4 when the third uses it or another load follows. An
  uncached load is the same with 4.87 and 6.
- **A miss fills its line for about 10 cycles**: its own word comes as an uncached load's does,
  after 6, but another load, even from the same line, waits for the whole line.
- **The ROM is slow uncached:** 33 cycles a load or a fetch through KSEG1, where the IOP boots.

Because the IOP boots from the ROM through KSEG1, its boot takes the console's time, and
everything after it starts later than when every instruction cost a cycle: the BIOS menu reaches
`rom1:DVDID` 1.5 s in where it had taken 0.7 s, and the disc boots load their programs 1.65 s
later.

## Booting, and the SIF

- **The boot is a handshake through SMFLAG.** *Observed.* Once the IOP is running, the EE reads
  `SMFLAG` as `0x10000`, "SIF hardware initialized" in ps2tek, then polls it for `0x20000` and
  `0x40000`, the later stages. Then the EE asks the IOP over the SIF to load `rom0:OSDSYS`; the
  IOP reads the ELF out of the ROM, reports `start address 0x100008`, and reboots itself, all
  before anything is drawn.
- **The IOP DMAC's `DMACINTEN` (`0x1F80157C`) starts at 1.** *Inferred.* Its bit 0 gates every
  channel's interrupt and the BIOS never writes it, so with 0 the first SIF1 packet's channel
  finished and no interrupt followed. ps2tek gives no reset value.
- **The SIF's details.** *Unverified,* from memory of PCSX2 and DobieStation, which ps2tek doesn't
  cover: sizes round up to quadwords, either top bit of a tag ends a transfer, the EE's tag sits in
  the first two words of a quadword, and the FIFO holds 8 quadwords.
- **The EE's accesses to the IOP's register page, `0x1F80xxxx`, are dropped.** *Observed.* The
  EE touches it during boot, at `0x1F801470` for one. Whether it programs anything there isn't
  settled; the boot gets through regardless.

### Round trips from the EE

*Measured* with `scripts/sif-probe`: the EE times round trips to a module on the IOP with Count,
64 of each, on the console and in the emulator's reference. Medians in EE cycles:

| Round trip | PS2 | Reference |
|---|---|---|
| A read of SMFLG, between two reads of Count | 7 | 3 |
| Mailbox: MSFLG set, an IOP thread polling it sets SMFLG | 284 | 246 |
| SIF command over SIF1, answered from its handler over SIF0 | 5,738 | 6,006 |
| RPC call to a server that returns at once | 18,330 | 19,024 |

Before the core's timing was modelled these were 15% to 30% short, and no latency between the CPUs
fitted them: what had looked like the SIF's latency was mostly the IOP's speed.

## Watching the IOP's software

Two ways of seeing what the IOP's modules do, which the emulator uses:

- **`li $0, n` marks every import.** *Observed.* A linked import stub is `j function` with
  `li $0, n` in its delay slot. Writing to `$0` does nothing, so that instruction appears nowhere
  else in practice, and the module's name sits in a header just before the stubs. Catching it
  finds every call between modules with no addresses, survives the IOP's reboots, and costs
  nothing on other instructions. It's how the emulator serves `host:`, which a retail BIOS
  doesn't have.
- **The IOP's console is a list of addresses.** *Observed.* The IOP has no console device, so
  ps2tek's method watches for the print routines' addresses. It works on this BIOS, but other code
  lands on those addresses after the reboot with nonsense sizes, which needs a guard.

## DMA

- **A channel's `BCR` can be written as two halfwords.** *Observed.* CLEARSPU writes the block
  size and count separately, so a register that kept only the last write saw `0x00300000`, a
  12 MB transfer.
- **There's a register block one past the twelve channels, at `0x1F801560`.** *Observed.* Sega
  Genesis Collection's own SIFMAN reads it before starting SIF0, and skips the transfer unless it
  reads 0; the BIOS's doesn't. ps2tek doesn't describe it.
- **Channels with nothing behind them still have to finish.** *In the emulator,* a channel with no
  device behind it finishes after the time its `BCR` implies, without moving data, and warns once.

## SIO2

SIO2 sends a queue of commands to the pads, memory cards, multitap and infrared port, and reads
their replies.

- **A start bit outranks the reset bits in `CTRL`.** *Observed.* SIO2MAN keeps `0x3BC` in `CTRL`
  and starts a transfer with `0x3BD`, so bits 2 and 3 are set on the start write too. Treating
  them as a reset throws away the bytes DMA has just queued, and every command goes out empty.
- **The status must be there as soon as the start bit is set.** *Observed.* SIO2MAN writes the
  start, reads `RECV1`, `RECV2` and `RECV3` straight away, and handles the interrupt after. Status
  given only at the end of a transfer reads as zero, "everything answered", and MTAPMAN then
  believes in a multitap with no slots. How long a console takes isn't known, only that the BIOS depends on
  this.
- **The queue stops at the first empty slot.** *Observed.* SIO2MAN doesn't clear the queue, so
  running all 16 slots reruns stale commands from longer transfers.
- **A command has a send length at bit 8 and a receive length at bit 18.** *Observed.* Under DMA
  each command takes a whole block in both directions: MCMAN uses 144-byte blocks, so input past
  the send length is thrown away and replies are padded.
- **`RECV1` has a bit for each command.** *Measured, with inferences.* MTAPMAN tests bit 16 + n to
  see whether command n was answered, and PADMAN sends both ports in one transfer, so one value for
  a whole transfer lets an empty port hide the pad. `0x1100` is every command answered and
  `0x1D100` the first unanswered; `0x2D100` for the second is derived. The console sets the bit
  too when a transfer runs past a reply (see [the pad](#how-many-bytes-the-pad-answers)). Keeping
  `RECV1` across a reset is inferred.
- **`RECV3` holds the transfer's length, received, in its high half.** *Measured*
  (`pad-lengths`): 0x30000 after 3 bytes, 0x50000 after 5, up to 0x150000 after 21, whether the
  pad answered them all or nothing was plugged in. Each transfer measured had one command;
  which of several commands' length it holds is taken to be the last's.
- **A port with nothing in it still answers.** *Observed.* After `rmreset start`, the IOP sends one
  command to the infrared port and spins on `RECV1` while it's zero. `0x1D100`, unanswered, lets
  the boot go on.
- **The port settings are the drivers'.** *Measured.* PADMAN's are SEND1 `0xFFC00505` and SEND2
  `0x00020014`; MCMAN's SEND1 `0xFFC00505` and SEND2 `0x000201F4`. Each transfer's SEND3 is the
  port, 0x40, and the lengths out and in. Values from memory got no answer at all.

### The pad

*Measured* by the pad suite: a list of SIO2 transfers, each 21 bytes, the longest a DualShock 2
answers, made through SIO2MAN's `sio2_transfer` with PADMAN's port settings. It records SIO2MAN's
copies of `RECV1`, `RECV2` and `RECV3` and every byte back. It walks the pad from whatever state
it was in to digital mode, through config mode's queries, to analog with pressures, sends config
commands outside config mode and commands no driver sends, reads a port with no pad, and puts the
pad back in digital mode.

Every reply in config mode is as other emulators have it: the model (0x45, a DualShock 2, saying
whether it's analog), the act and comb tables (0x46 and 0x47), the modes (0x4C), the mask (0x41),
setting the mode (0x44), mapping the motors (0x4D, six 0xFF), enabling pressures (0x4F), and the
pressure buttons' VREF (0x40, `00 00 02 00 00 5A`). The last two were from documentation, for
Gran Turismo 4's pad driver. So are reads in digital, analog and pressure modes, with the
pressures of untouched buttons all 0. What they don't have:

#### How many bytes the pad answers

A pad answers as many bytes as its reply has, and no more: 5 for a read in digital mode, 9 in
analog mode, 21 with pressures, and 9 for anything in config mode. Past them, the line rests at
0xFF. A transfer longer than the reply sets the command's bit in `RECV1`, as a missing device does
(0x1D100 for the first command), so `RECV1` reads 0x1100 only when every command was answered in
full.

#### Config commands outside config mode

Outside config mode, a config command gets the pad's mode byte back and nothing more: `FF 41 FF`.

#### Commands no driver sends

In config mode, 0x48 answers `00 00 00 00 01 00`, and 0x4E answers as 0x41 does, with the
pressure mask. 0x49, 0x4A and 0x4B answer zeros.

#### Whether a pad is polled at all

*Observed,* by reading OSDSYS in RAM. An OSDSYS thread at `0x206E00` calls `padPortOpen` only when
`padGetConnection` says a slot is connected. PADMAN sets that from a detection pass every 30
frames, which first asks SIO2MAN to select the slot, and MTAPMAN hooks that request, so the
multitap's answer decides whether a plain pad is ever polled. A wrong one stops the pad with no
error anywhere.

### The memory card

*Measured* by the card suite, which uses only commands that read: a probe (0x11), the card's specs
(0x26), its terminator, asked for (0x28) and set (0x27), changed and put back, the read address
(0x23), page 0 read in four pieces of 128 bytes and its 16 bytes of ECC (0x43), and the end of a
read (0x81). Nothing writes, erases or authenticates. The data a read returns is blanked before
it's saved or compared, and its checksum replaced with whether it was right, so no save is kept,
of the console's card or of the formatted card the emulator gets.

Three things about real cards decide how a probe must treat them:

- **A card answers nothing until it's authenticated.** After it's inserted, a card ignores every
  command but MagicGate's, until the BIOS's MCMAN has authenticated it. So the loader has MCMAN
  look at both slots first, through libmc.
- **A transfer must be exactly as long as the reply.** One that stops short leaves the card in the
  middle of the command, and it answers nothing after that until it's reinserted.
- **MCMAN sets the terminator to 0x5A.** A card starts at 0x55, and MCMAN checks for it.

A reply is the command's bytes, during which the card answers 0xFF, then the acknowledge (0x2B),
then any data and its checksum, an XOR, then the terminator: a probe is 4 bytes, the specs 13, a
read address 9, a read 6 more than its data. A reply ending in 0x66 is an error (*observed* in
MCMAN). Asking for the terminator answers `FF FF 2B term term`, and setting it ends with the new
one. The specs are 512-byte pages, 16 to a block, 16384 pages.
Its replies were first read out of SECRMAN and MCMAN in the ROM, where the acknowledge's place
differed from memory.

**MagicGate** is stubbed. *Observed.* Each of MCMAN's `0xF0` authentication steps has its own
shape: steps 1, 2, 4, 0xF, 0x11 and 0x13 send data, 6, 7 and 0xB take data, and the rest only
acknowledge. SECRMAN asks the drive to verify the card with S commands `0x80` to `0x8F` and tests only the first result byte.
Software that wants a real signature won't get one. None of it is probed: it would talk to the
console's card, and it's copy protection.

## The CDVD

The drive's registers are at `0x1F402000`, and on both buses. *Observed:* OSDSYS reads the disc's
type at `0x1F40200F` from the EE.

- **The S status's bit 6 means *no* result.** *Observed.* The IOP drains old results until bit 6
  of `0x1F402017` is set, so a register reading zero says a result is always waiting.

### The drive controller's S commands

*Measured* by the drive suite, which sends the S commands that only read through the registers as
CDVDMAN does, with interrupts off: the controller's version (0x03 with 0x00), the clock (0x08), the
model (0x17), the question about DVDs CDVDMAN asks at boot (0x15), and the console's settings,
opened for reading, a block read and closed (0x40, 0x41, 0x43). Every command finishes, with the
status register's bits before and after and the number of result bytes.

The values are the console's own, and this one is another model than the emulator's BIOS, so they
aren't compared: its controller is version 1.2.4 (`01 02 04 00`), against the emulator's
`03 06 02 00`; its model is `SCPH-30001`, in two halves of 8 bytes by the command's one
parameter (`drive-model`), where the emulator answers zeros; and it answers 0 to
0x15, the emulator 5. The clock and the settings differ by their nature.

Two more every game sends match exactly, results included: 0x05, which clears the sticky status
register (0x0B, 0x1E before it here, with a disc in the drive) and answers 0, and 0x1B, which
cancels a power-off and answers 0.

**The console's settings** are written with S command `0x42` and fit in one checksummed block.
*Observed.* After the BIOS's first-run setup, one 16-byte block is non-zero: area 1, block 1,
`30 21 81 0E`, zeros, and a last byte of `E0`, the sum of the others. The area and block are a
reading of what OSDSYS sends, not documented. `--config` keeps them.

### Boot certification

*Measured.* Started through ps2link, the console's drive never said it was ready, so every read
failed: `sceCdRead` returned 0, `sceCdDiskReady(1)` said not ready (6) however long it was given,
and `sceCdInit`, which waits for the drive without limit, hung the console. The drive itself was
well: spinning, paused (0x0A), and knowing the disc for a PS2 DVD (0x14). Its N status register
read 0x0A and never set 0x40, the ready bit every N command waits for. A break didn't change it,
nor did opening and closing the tray, and a standby written straight to it was busy for a
millisecond and then refused (CDVDMAN's error 0x13, not ready).

What it was waiting for is boot certification: S command 0x1A, with four bytes from
`rom0:ROMVER`, the version's two numbers and the region and type letters (1, 10, `A`, `C` here).
The browser sends it at power-on; booting into ps2link skipped it. After it the N status reads
0x4A, ready, and stays so until the console is turned off. The command answers 0 on this console,
though it worked. The disc suite certifies first, so it works however the console was
started.

### Booting a disc

- **A disc's key spells out its boot program.** *Observed.* OSDSYS reads the disc key twice, in
  modes 75 and 3075, and rejects a key whose first five bytes are zero or differ between reads. It
  then rebuilds a name such as `SLUS_123.45` from the key's bits, to compare with `BOOT2` in
  `SYSTEM.CNF`. The program's name has to have that form, so a disc can't boot
  `MYGAME.ELF`. The comparison with `SYSTEM.CNF` is inferred from the routine beside the key
  check, and hasn't been tried with a mismatch.
- **The drive decodes the PS2 logo as it reads it.** *Observed.* A disc's first 12 sectors hold
  the logo, every byte XORed with the fifth byte of the disc's key. PS2LOGO writes 0x1F40203A
  before reading them, and the drive hands back the sectors decoded: with bit 0 set, each byte
  XORed with that key byte, and with bit 1, then rotated right by bits 4 to 6. The bits are
  PCSX2's; the logo needs only the XOR. Whether the drive decodes a DVD sector's header as well as
  its data hasn't been tried.
- **On a DVD, the path table is at sector 257.** *Observed.* CDVDMAN ignores the path table's
  location in the volume descriptor. A homemade image without one there falls back to the menu,
  though the same files boot as a CD.

### Reading the disc

*Measured* by the disc suite, which reads through CDVDMAN's `sceCdRead` and times each read from
the call until `sceCdSync` says it's done, polling without sleeping, in the IOP's clock. It keeps
an FNV-1a hash of each read, never the sectors, and every hash matches the ISO the emulator reads.
CDVDMAN sends a read of up to 64 sectors to the drive as one N command, so up to there these are
the drive's own times. They repeat from run to run within a few percent, except where a seek's
start differs. More experiments, not in the suite, read with pauses between, at other sizes and
alignments.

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

### Reading as a game does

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
  significant bit first. Every header and EDC read matches these. 0x20 is the flag for a reflectivity of
  40% or less, which a dual-layer disc has.
- **Streaming pauses every 64 sectors, by the speed byte.** Runs of 16-sector reads in order
  after a one-sector seek take about 1.7 ms each, except the first, 5 to 10 ms, as the window
  fills, and every fourth from the third: the read of sectors 48 to 63 past the seek, then 112
  to 127, then 176 to 191. Those wait, very nearly the same in both runs:

  | Speed | Inside (20,000) | Middle (302,432) | Outside (600,784) |
  |---|---|---|---|
  | 0x02 | 39 to 65 ms, then 13 to 18 | 42 to 44, then 24 to 26 | 57 to 58, then 38 |
  | 0x83 | 38, then 14 to 17 | 31, then 5.5 | 30, then none |

  At 0x83 that's 7 MB/s near the inside and 12 in the middle, and streaming outruns the reads
  further out. At 0x02 it's slower farther out: 6.5, 4.2 and 3 MB/s.
- **64-sector reads are slower than at the BIOS's speed:** after a seek of 2,048 sectors back,
  117 to 120 ms at the inside and 127 to 130 in the middle, at both speeds, and the next 64 in
  69 to 75 ms, where 0x06 took 57.
- **Changing speed costs a seek:** 100 ms to 0x02 and 205 ms to 0x83 here. Seeks themselves
  take about what they did with 0x06.

### The table of contents, and the drive's other commands

*Measured* by the `toc` suite, which reads the table of contents through CDVDMAN's `sceCdGetToc`,
N command 0x09, three times, and times seeks (0x05), pauses (0x04), stops (0x03) and standbys
through CDVDMAN, with the drive's status before and after.

- **A DVD's table of contents is PCSX2's layout, with an EDC.** Of its 2064 bytes, the first
  2060 match PCSX2's, the physical format information with the first layer's last sector, and
  the last four are an EDC over them, as a sector's is. It takes 1.5 to
  1.7 s when the drive has to spin up first, and 144 ms when it doesn't. A CD's table, in the
  emulator, is PCSX2's too, unmeasured: first and last tracks and the lead-out, then each track's
  type (0x41 for mode 1, 0x61 for mode 2, 0x01 for audio) and start, in BCD minutes, seconds and
  frames from 00:02:00, track n at byte 10n + 30.
- **A seek on its own takes 45 ms less than a read's,** and 8.5 ms at least: 8.5 ms for 15
  sectors, 23 for 983, 126 for 300,000. The drive is left there with nothing read, so the read
  that follows still takes 50 to 70 ms, the shortest seek.
- **A pause takes 2 to 3 ms when the drive is already paused.** Status 0x0A after.
- **A stop takes 890 ms and leaves the drive status at 0.** What comes next spins the drive up:
  a pause 1.5 s, a table of contents 1.5 s. A read of the last sector read before the stop,
  though, comes back in 1.3 ms. A standby from paused takes 300 ms.

### Disc images

## In the emulator

What the emulator does with what's above, kept apart from it: none of this is the console's.
How closely it matches each suite is in [accuracy-status.md](../accuracy-status.md).

**The core's timing.** `src/iop/iop_timing.h` charges all of this in both machines, and
`scripts/iop-timing` gives the console's figures to within 10% everywhere but one: a miss followed
only by work that doesn't need it, 2.53 an instruction against 2.26, as the fill's 10 cycles are
fitted to the chains of loads, which run within 2%. Taken without measuring: both caches
direct-mapped, the instruction cache's lines 16 bytes as the data cache's are, the ROM's lines
when they're cached, and stores to registers as main memory's.

**Round trips from the EE.** In the reference, what the IOP sends the EE arrives a fixed latency late, 512 EE cycles. These
round trips can't measure it: from 8 cycles to 1,024 the SIF command takes 6,006 cycles and an RPC
18,912 to 19,208, and only from about 2,048 do they grow (10,845 and 19,024 at 2,048; 15,411 and
37,828 at 8,192). The IOP may run up to the latency behind the EE, so a reply it sends while
behind reaches the EE about when the EE gets there, however long the latency is, as long as the
EE doesn't need it sooner. The mailbox goes through the registers, which the EE reads with the
IOP at its own time, and doesn't depend on it at all. So what's left, the command 5% and an RPC
4% slower here than on the console, lies in the two CPUs' software and timing, not the SIF. And
512 stays: below it the reference slows (1.5 billion cycles of the BIOS menu took 23 s at 512,
29 s at 128 and 51 s at 32, with the same picture), and above it the round trips begin to
stretch.

### How the emulator times a DVD's reads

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
- the occasional pauses while streaming on blocks, which the model spreads out as a steady rate;
- N 0x08's pauses every 64 sectors, and its slower 64-sector reads.

With these times a game loads as late as on a console, and input that was timed against a fixed
read time lands on other screens: the game recipes wait for what the game does instead.

**Disc images.** `--disc` takes an `.iso` of 2048-byte sectors, a `.bin` of raw 2352-byte ones,
found by the sync pattern at its start, or a `.cue` sheet over one or more `.bin` files, with
tracks in modes 1 and 2, audio, pregaps the files leave out, and INDEX 00 before INDEX 01. A CD
read can ask for 2328 bytes a sector, from the data on, or 2340, from the header; for an image
with only the data, the sync, header and form 1 subheader are made up around it. A dual-layer DVD
image holds both layers in turn: the first layer's volume descriptor gives its size, and the
second starts with a volume descriptor of its own, as PCSX2 finds it. Reads from the second layer
report layer 1 and number its sectors from 0x30000 again.

**DMA.** The emulator merges partial writes into a channel's registers, but not into the global ones, as `DICR`'s flags clear on a write of 1.

**DMA.** The emulator reads the register ps2tek doesn't describe as 0 and ignores writes to it.

**SIO2.** The emulator works out a transfer's results on the start write and only delays the interrupt.

**Boot certification.** The emulator answers 1 to boot certification, and doesn't require it before reads, as the browser certifies at boot anyway.

**Booting a disc.** The emulator decodes a DVD sector's data alone, not its header.

**The table of contents, and the drive's other commands.** After a stop or a standby the emulator keeps the status at 0x0A and doesn't stop; no game measured sends either, so it's left so.

**The memory card.** SECRMAN's S commands `0x80` to `0x8F`, which verify a card, are all answered with zeros, so any card passes.

**Booting a disc.** A disc image has no key, so the emulator works it out from `SYSTEM.CNF`, as the drive does when a disc goes in.

**Reading as a game does.** The emulator keeps PCSX2's flags byte of 0x20 for dual-layer discs, unmeasured.

## Open

What isn't known or isn't compared yet:

- **The sticks.** An untouched DualShock 2's sticks rest a little off centre (0x86, 0x7A, 0x73
  and 0x84 on this one), so an analog reply's four stick bytes aren't compared.
- **How long an SIO2 transfer takes.** The emulator answers at once and delays only the interrupt.
- **The core's unmeasured details:** whether the caches are direct-mapped, the instruction cache's
  line size, the ROM's lines when cached, and stores to registers.
- **The SIF's own latency,** which the round trips above can't see below about 1,000 EE cycles;
  timing it would need the two CPUs' clocks compared directly. The SIF's FIFO depth and tag rules
  are unverified.
- **The SPU2's bus registers.** With the IOP reset and no sound module loaded, the SPU2's
  registers raise data bus errors until `0xBF900000` is written to `0xBF801404`; `0xBF900800`
  and up presumably wait for `0xBF80140C`, which wasn't tried. ps2mcp's authors give six
  writes that put all of it on the bus, the ones PS2SDK's libsd begins with (2026-12-04,
  theirs and not measured here): those two, `0xBF8010F0 |= 0x80000`, `0xBF801570 |= 8`, and
  `0x200B31E1` to `0xBF801014` and `0xBF801414`; `0xBF801C00`, which read before, is a bus
  error after. The emulator has neither the
  registers nor the bus errors, and answers from reset
  ([discoveries.md](../discoveries.md)).
- **`DMACINTEN`'s reset value,** and whether the SIF needs its SBUS interrupts.
- **The timers' gates,** which aren't modelled.
- **The CDVD's writes to `0x1F402006` and `0x1F40203A`,** whose purpose isn't known.
- **Why the drive streams four times slower from partway into an ECC block,** and why N 0x08's
  reads pause every 64 sectors and, at speed 0x02, stream slower towards the outside.
- **The drive's spin up, its stopping when left alone, and spindle speed changes,** measured in
  part and not modelled.
- **The EE's accesses to `0x1F80xxxx`,** dropped.
- **MagicGate and DNAS,** left alone on purpose.
