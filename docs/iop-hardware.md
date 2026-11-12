# The IOP's hardware, measured

What a real PlayStation 2's IOP-side hardware does, measured by an IOP module that runs tests and
writes what it finds back to `host:`: so far the pad and the memory card, through SIO2, and the
CDVD's drive controller and its reads. It's written for anyone emulating these parts, or driving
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

The disc suite reads through CDVDMAN's `sceCdRead`, at most 16 sectors at a time, and times each
read from the call until `sceCdSync` says it's done, polling without sleeping, in the IOP's clock.
It keeps an FNV-1a hash of each read, never the sectors, and every hash matches the ISO the
emulator reads. The times are reported, not compared. They repeat from run to run within a few
percent, except where a seek's start differs.

The emulator answers every read 0.56 ms after it's asked, whatever its size or where it is. A
PS2 answers like this, at the maximum spindle speed:

- **Any read takes at least 1.1 ms.** A sector read again, or the next one after the last read,
  takes 1.05 to 1.2 ms; 4 sectors take 1.4, 8 take 1.7. Past what the drive has already read,
  16 sectors straight after a seek take 5.7 ms.
- **In order, the drive reads ahead, at a rate that grows towards the disc's outside,** as a
  disc turning at a constant speed would. In runs of 16-sector reads each starting on a 16-sector
  ECC block, a read takes about 2 ms while the drive keeps ahead, with a pause of 12 to 17 ms
  every 8 to 20 reads. Over 4 MB that's 8.4 MB/s near the inside (sector 20,000), 10.6 at the
  middle (300,000) and 13.3 near the outside (580,000).
- **Off a block's start, streaming is a quarter as fast.** The same runs starting even one
  sector into an ECC block pause for 36 ms every third read, wherever the start is: 2.4 MB/s at
  the middle.
- **A seek takes longer the farther it goes:** 7 ms for 16 sectors; 47 for 64; about 74 from
  256 to 1,024; 88 for 4,096; 110 for 16,384; 133 for 65,536; 169 for 262,144; and 201 for
  504,003, most of the disc. Going back costs about the same as going out.
- **The first read after the drive stops** takes 1.5 to 1.6 s, the spin up. Between runs the
  drive stops, and `sceCdStandby` then answers 0, as if refused, and the drive stays stopped
  until the read.
- **Changing the spindle speed** costs a seek of 100 to 450 ms. At x1 (spindle setting 2),
  16 sectors took 17 to 146 ms; at the others, 9 to 10 ms.

## Measured, not yet modelled

The emulator's reads don't take these times yet: a model would need the drive's position, its
read-ahead, the ECC blocks and the seek curve, and it would change how every game's loading
behaves. Nor does it require boot certification before reads; the BIOS's browser certifies at
boot anyway.

## Not compared

- **The sticks.** An untouched DualShock 2's sticks rest a little off centre (0x86, 0x7A, 0x73
  and 0x84 on this one), so an analog reply's four stick bytes aren't compared.
- **RECV3.** It reads 0x150000 after these 21-byte transfers, and 0x30000 after PADMAN's of 5,
  by no rule found yet. The emulator gives 0.
