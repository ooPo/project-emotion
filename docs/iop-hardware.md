# The IOP's hardware, measured

What a real PlayStation 2's IOP-side hardware does, measured by an IOP module that runs tests and
writes what it finds back to `host:`. It starts with the pad, through SIO2. It's written for
anyone emulating these parts, or driving them directly, who needs more than the documentation
says.

Everything here was measured on one console, a networked PS2 running ps2link, with an official
DualShock 2 in the first port, untouched. The data is in `tests/hardware/results`, as
`iop-*.in.gz` and `iop-*.out.gz`, and `scripts/iop-probe` repeats every measurement; `--offline`
compares the emulator with the saved answers.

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

## Not compared

- **The sticks.** An untouched DualShock 2's sticks rest a little off centre (0x86, 0x7A, 0x73
  and 0x84 on this one), so an analog reply's four stick bytes aren't compared.
- **RECV3.** It reads 0x150000 after these 21-byte transfers, and 0x30000 after PADMAN's of 5,
  by no rule found yet. The emulator gives 0.
