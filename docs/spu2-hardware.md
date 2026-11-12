# The SPU2's voices, measured

What a real PlayStation 2's SPU2 does with a voice, measured through its registers: the envelope
(ENVX), where the voice reads sound RAM (NAX) and its end flag (ENDX), around key on and key off
and through blocks, loops and ends. It's written for anyone emulating the SPU2, or driving it
directly, who needs more than the PlayStation's documentation, which the emulator had followed.

Everything here was measured on one console, a networked PS2 running ps2link, by the IOP probe
(see [iop-hardware.md](iop-hardware.md)). The data is in `tests/hardware/results`, as
`iop-spu.in.gz` and `iop-spu.out.gz`, and `scripts/iop-probe --only spu` repeats every
measurement; `--offline` compares the emulator with the saved answers.

## How it's measured

The probe module writes the SPU2's registers directly, from the IOP. It sets the SPU2 up as the
SDK's libsd does, writes silent ADPCM to sound RAM through core 0's data port, 32 halfwords at a
time with the attributes' IO mode, and keys voice 0 on and off. Every voice's volume, and the
master volumes, stay at 0, so the console makes no sound.

A watch writes one register, key on or key off, and then reads up to four registers at fixed
intervals of the IOP's clock, every sample (768 IOP cycles, at 48 kHz) or every quarter of one,
with interrupts off. Each reading has its time. The console's readings drift a little from the
interval, as the loop can't always keep up; the emulator's IOP runs in slices and sometimes
reads two samples apart. So the comparison lines the two runs up in time, and lets a reading
match the other side's within a sample and a half, or for a changing register fall between
them. Against the emulator as it was before these measurements, 20 of the suite's 37 tests
differ; now none do.

## Setting the SPU2 up

Under ps2link, the SPU2's voices don't run at all: keyed on, a voice's NAX stays still, its
envelope at 0, and its end flag never sets. libsd's reset of the S/PDIF output register (0x7C0:
0, a pause, then 0x8000) starts them. The suite does that, with the SSBUS settings libsd writes,
before anything else.

## What's the same as the emulator had it

The envelope's rates, which the emulator took from the PlayStation's SPU: every linear attack
rate from 0x00 to 0x33 steps by 7, 6, 5 or 4, shifted by 11 less the rate's shift, every sample,
as documented; the slower rates wait 2 to the shift less 11 samples between steps. Decay always
falls exponentially, with its shift straight from ADSR1's 4 bits. Sustain and release, linear
and exponential, increase and decrease, at the rates measured. A voice's pitch: at 0x1000 a voice
reads a halfword of four samples every 4 samples, at 0x2000 every 2, at 0x800 every 8.

## What isn't

### The envelope

- **An exponential decrease rounds its step down.** From 0x7FFF, a decay at shift 1 goes to
  0x5FFF, not 0x6000: the step, -8192 scaled by the level over 0x8000, is -8191.75, and the PS2
  takes -8192. Every exponential decrease measured, decay, sustain and release, fits this.
- **Each phase waits a whole period before its first step.** A rate that steps every 2 samples
  first steps on the second sample of its phase, not the first; a slow rate, such as 0x7C or
  0x7F, doesn't move at all in the 200 samples watched. The emulator had stepped at once on
  entering a phase.
- **An exponential attack past 0x6000 slows as two more of shift,** not as four times the wait:
  at rate 0x10 it climbs 0xE0 every sample, not 0x380 every fourth. The two are the same at
  shifts of 11 and more.
- **A release can overshoot 0.** A linear release at rate 0 from 0x1FFF reads back as 0xDFFF,
  that is -0x2001, for one sample, and from 0x3FFF as 0xFFFF; then the level is 0.

### Key on and key off

- **They take effect on the next even sample.** A key on or off written takes effect one to two
  samples later, spread over two samples from run to run.
- **Keyed on, a voice fetches for six samples before it plays.** As key on takes effect, the end
  flag clears and the envelope drops to 0. A sample later NAX is the start address plus 2: the
  block's header and first halfword have been read. Two samples after that, plus 3, then plus 4
  and plus 5 a sample apart. The envelope starts the sample after, six after key on took effect,
  so 6.5 to 8.3 samples after the write, and the voice decodes from the next.

### Where a voice reads, and its flags

- **NAX is where the voice fetches next,** a halfword at a time, four halfwords ahead of the one
  it's decoding, and it never shows a header: from a block's last halfword it goes straight to
  the next block's first. The emulator had shown the address of the block being played.
- **A block's flags take effect as the voice fetches past its end,** about 16 samples before it
  has played the block's last: the end flag sets, and NAX jumps to the loop address, then.
- **An end without repeat mutes the voice and jumps to the loop address too.** The envelope
  drops to 0 a sample after the jump, and the voice goes on fetching from the loop address, its
  end flag set.
- **A voice never stops.** Released to 0, or muted at an end, a voice goes on reading and
  stepping through sound RAM, setting its end flag each time it passes an end, and could raise
  an IRQ. Even voices no one has keyed on since a reset run. The emulator had stopped a voice
  whose envelope reached 0.

## Not measured yet

The decoded samples themselves, and so the interpolation, the filters and noise; pitch
modulation; volume sweeps; the IRQ address; reverb; AutoDMA and the cores' output. These would
need the SPU2's output, or sound RAM read back, which the probe doesn't do yet.
