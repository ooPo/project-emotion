# The SPU2

What a PlayStation 2's SPU2 does: its voices, from key on through the envelope, the reading of
sound RAM and the decoding; how a core mixes its voices and input; its reverb; its IRQ; AutoDMA;
and what the BIOS's drivers wait for. It's written for anyone emulating the SPU2, or driving it
directly, who needs more than the PlayStation's documentation, which the emulator had followed,
and it's the one place this project keeps what it knows about the SPU2:
[discoveries.md](../discoveries.md) only tells the story of the surprises, and links here.

Each fact says how it's known:

- **Measured:** on a console, by the IOP probe, with the answers kept in `tests/hardware/results`.
- **Observed:** in the BIOS's code, or in what the BIOS and games do on the emulator.
- **Unmeasured:** taken from psx-spx's description of the PlayStation's SPU, which the SPU2's
  voices descend from, and not yet checked on a PS2.

Everything not marked otherwise is measured. Where the emulator had something else, it says so;
all of those are fixed.

## The console, and how it's measured

Everything measured here was measured on one console, a SCPH-30001 ([which one, exactly](README.md#the-console)), a networked PS2 running ps2link, by the IOP
probe (see [iop-hardware.md](iop-hardware.md#the-console-and-how-its-measured)). The data is in
`tests/hardware/results`, as `iop-spu.in.gz` and `iop-spu.out.gz`, and
`scripts/iop-probe --only spu` repeats every measurement, as `--only irq`, `--only autodma` and
`--only core1` do the later suites'; `--offline` compares the emulator with the saved answers.

The probe module writes the SPU2's registers directly, from the IOP. It sets the SPU2 up as the
SDK's libsd does, writes ADPCM to sound RAM through core 0's data port, 32 halfwords at a time
with the attributes' IO mode, keys voices on and off, and reads sound RAM back through core 0's
DMA channel. Core 1's master volume stays at 0, so the console makes no sound, whatever core 0
does.

A watch writes one register, key on or key off, and then reads up to four registers at fixed
intervals of the IOP's clock, every sample (768 IOP cycles, at 48 kHz) or every quarter of one,
with interrupts off. Each reading has its time. The console's readings drift a little from the
interval, as the loop can't always keep up; the emulator's IOP runs in slices and sometimes
reads two samples apart. So the comparison lines the two runs up in time, and lets a reading
match the other side's within a sample and a half, or for a changing register fall between
them. Sound RAM read back is compared as the sections below say. Against the emulator as it was
before the first of these measurements, 20 of the 37 tests the suite had then differed. Now it
has 71, and all of them match.

### Setting the SPU2 up

Under ps2link, the SPU2's voices don't run at all: keyed on, a voice's NAX stays still, its
envelope at 0, and its end flag never sets. libsd's reset of the S/PDIF output register (0x7C0:
0, a pause, then 0x8000) starts them. The suite does that, with the SSBUS settings libsd writes,
before anything else. It also sets every core's volumes to 0 and AutoDMA off, as libsd's reset
does: left as a reset leaves them, they read back as anything, the effect volume lets in what
the reverb's work area holds, and AutoDMA may be what twice cut the console off the network.

### The probe and the network

Twice the console fell off the network partway through runs that read sound RAM back. Reading
through IOP DMA channel 4 raises that channel's interrupt, which nothing in the probe handles, as
libsd would; the read now masks it and clears its flag, and AutoDMA is turned off first, as
libsd's reset does. Every run since, a dozen and more, has gone through. The IRQ suite then found
the IOP's interrupt for the SPU2 itself enabled under ps2link (bit 9 of 0xBF801074), with no
handler of libsd's to clear the SPU2's flag: a sound RAM read or write across an IRQ address left
there could have raised it over and over. The `irq` suite masks it first; the others haven't
needed to.

## Status and attributes

What the BIOS's drivers wait for, *observed* by disassembling LIBSD and CLEARSPU from the ROM,
whose `SPU:T/O` messages say when a wait gave up:

- **After enabling a core, a driver wants `STATX & 0x7FF` to be zero.**
- **Before a transfer, it waits for `STATX` bit 10 to clear,** in one place with no timeout.
- **In its DMA callback, it waits for `STATX` bit 7 to rise.**

*In the emulator,* `STATX` is zero after enabling, loses bit 7 when the attributes pick a
transfer mode, and gains it when the DMA channel finishes. Port transfers finish at once, so bit
10 stays clear. Both cores' `STATX` at rest match the console.

The attributes' bits, as far as they're known:

| Bit | What |
|---|---|
| 14 | Lets the core's voices into its output; without it they drop out, but the core's input still plays. It doesn't mute the whole core |
| 15 | Doesn't silence a running core. Once, with it clear, the input dropped out too, which isn't settled |
| 7 | Lets the reverb write its work area; the reverb runs and is heard either way |
| 6 | Enables the IRQ |
| 0 | Set on core 1 by every game; not measured, as its effect could only be heard |

## Voices

### The envelope

The rates are the PlayStation's, as the emulator had them: every linear attack rate from 0x00 to
0x33 steps by 7, 6, 5 or 4, shifted by 11 less the rate's shift, every sample, as documented; the
slower rates wait 2 to the shift less 11 samples between steps. Decay always falls
exponentially, with its shift straight from ADSR1's 4 bits. Sustain and release, linear and
exponential, increase and decrease, at the rates measured. Around them:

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

A voice's pitch is as documented: at 0x1000 a voice reads a halfword of four samples every 4
samples, at 0x2000 every 2, at 0x800 every 8.

- **NAX is where the voice fetches next,** a halfword at a time, four halfwords ahead of the one
  it's decoding, and it never shows a header: from a block's last halfword it goes straight to
  the next block's first. The emulator had shown the address of the block being played.
- **The voice reads a halfword a sample after NAX moves to it,** as the IRQ shows (see
  [the IRQ](#the-irq)), and a block's header with its first halfword.
- **A block's flags take effect as the voice fetches past its end,** about 16 samples before it
  has played the block's last: the end flag sets, and NAX jumps to the loop address, then.
- **An end without repeat mutes the voice and jumps to the loop address too.** The envelope
  drops to 0 a sample after the jump, and the voice goes on fetching from the loop address, its
  end flag set.
- **A voice never stops.** Released to 0, or muted at an end, a voice goes on reading and
  stepping through sound RAM, setting its end flag each time it passes an end, and could raise
  an IRQ. Even voices no one has keyed on since a reset run. The emulator had stopped a voice
  whose envelope reached 0; now all 48 decode every sample, as the fetching, which the end flags
  and IRQs follow, can't be skipped.

### Decoding

With voice 1's ring in sound RAM (see [below](#what-the-spu2-writes-to-sound-ram)), the suite
compares a voice's samples exactly: a one-shot sample of five blocks, one through each of the
five filters, at shifts from 2 to 10, at seven pitches, read back while the whole of it is still
in the ring.

- **Prediction rounds down:** the two filter products are summed and shifted right by 6.
- **The interpolation sums its four products before shifting by 15,** with psx-spx's Gaussian
  table, weighing the last four samples by the top eight bits of the voice's fraction: a constant
  0x4000 at position 0 comes out as 16320, where shifting each product first gives 16318.
- **What's heard runs ahead of the fetching.** At the envelope's first sample, the newest of the
  four samples interpolated is the fourth of the data, with one pitch step added: the position is
  3 samples and a step in, in 4096ths. The fetching, which NAX shows, keeps its own, later pace.
- **A handful of samples come out one higher on the PS2** than the emulator gives: five of 971,
  three of them the same four samples at position 0. An entry or two of the Gaussian table may
  differ by one from psx-spx's.

### What the emulator takes from the PlayStation, unmeasured

No game measured uses these but pitch modulation, seen four times, so they're psx-spx's:

- **Pitch** past 0x3FFF becomes 0x4000. With PMON, the previous voice's output, plus 0x8000,
  scales the step, with psx-spx's sign glitch for pitches past 0x7FFF. Voice 0 can't be
  modulated. *Measured* against this once, by `spu-games`' modulated test: voice 1 at pitch
  0x0C00 reading silence, keyed on with voice 0 playing a square wave at 0x1000. The rates come
  out right, a halfword about every 3 samples while voice 0 is high and about 29 samples while
  it's low, every 112 samples, but the emulator's slow stretches fall a few samples off where
  voice 1 is reading: 75 of 397 readings differ. Perhaps the modulation uses voice 0's output a
  sample late or early; not modelled yet.
- **Noise** is one 16-bit shift register a core, clocked by the attributes' shift and step, and a
  voice in NON plays it in place of its samples while still stepping through them, so its end
  flags and address carry on.
- **Volume sweeps**, for voices and the master volume, step as an envelope does, from wherever the
  volume was, whether the voice plays or not, and a voice's current volume reads back at offsets
  0xC and 0xE.

## What the SPU2 writes to sound RAM

The probe reads sound RAM back through core 0's DMA channel, as libsd does. Each sample, both
cores write several signals into rings of 512 halfwords at the bottom of sound RAM, all at the
same position, which advances one each sample:

| Halfwords | What |
|---|---|
| 0x400, 0x600 | core 0's voices 1 and 3, after the envelope and before the volume |
| 0x800, 0xA00 | core 0's output, left and right, after the master volume: core 1's external input |
| 0xC00, 0xE00 | core 1's voices 1 and 3 |
| 0x1000, 0x1200, 0x1400, 0x1600 | core 0's voices mixed, dry left and right, wet left and right |
| 0x1800 to 0x1E00 | core 1's, the same |

A voice's sample lands a position behind the mixes it goes into. The mixes are written whatever
the output mix and the attributes say, and the wet ones whether reverb is on or not. These are
where PCSX2 puts them; the emulator had written none of them. Reading a ring in time matters:
read after the sample has left it, an empty ring matches an emulator that writes nothing.

## Mixing

- **The output mix (MMIX) takes the external input from bits 0 to 3, the core's input from 4 to
  7, and the voices from 8 to 11,** each as wet right, wet left, dry right, dry left. The emulator
  had the voices and the external input the other way round.
- **Attribute bit 14 gates only the voices,** as in [the table above](#status-and-attributes).
  *Observed:* both cores of the BIOS write 0xC000, so reading it as a mute bit makes a perfectly
  silent run with every voice keyed on.
- **A core plays its input buffer even without AutoDMA,** at 0x2000 for core 0, left then right
  0x200 halfwords on, at the rings' position, without clearing what it played.
- **Volumes round down:** a sample is multiplied by the volume and shifted right by 15. A voice's
  and the master volumes are their register shifted left by one, the input volume as it is. The
  emulator had divided, rounding toward zero.

## Reverb

The registers keep the PlayStation's order, as 32-bit pairs, and the BIOS's reverb values have
the shape of the PlayStation's presets, with `IN_COEF` at 0x8000 (*observed*). Sound is written
ahead of a moving cursor and read back when the cursor reaches it, so in a delay line the writer
has the larger offset.

The suite feeds a short burst from voice 1 into core 0's wet mix alone, through a reverb set up
in a small work area, first as plain delays, then with each path added alone (each all-pass
filter, the wall's feedback, a reflection below unity, the crossed "diff" lines, all four comb
taps), then everything together, and compares core 0's output, lined up on the burst in the wet
mix's ring. The emulator's reverb had come from the PlayStation's, with plain averaging for the
change of rate and the effect volume shifted as a voice's is, which made 0x7FFF -2 and the reverb
nearly silent; PCSX2's is far closer. What a PS2 does:

- **Each side runs at half rate, on alternate samples: the right on even ones, the left on odd
  ones.** The delay lines' cursor moves on at each odd sample, between the right side's step and
  the left's; a line one side writes and the other reads, as the crossed "diff" lines do, shows
  which, by an echo two samples early on one side and two late on the other.
- **The rate is halved and doubled again through 39-tap filters**, PCSX2's, taking the last 39
  samples including the current one. PCSX2 leaves the current one out and puts the left side on
  even samples, which comes out two samples late, and wrong where the sides cross.
- **The reverb always runs, and is always heard.** Attribute bit 7 only lets it write its work
  area: with it off, what the work area holds still comes out.
- **The effect volume is a plain 16-bit volume**, 0x7FFF nearly one, not shifted as a voice's or
  the master volume is.
- **The formulas are PCSX2's**, each product shifted right by 15. Through every path, the output
  matches within one, and with everything together within three, the rounding the feedback
  gathers up. The faint -1s the filters leave in the work area around a burst are sometimes -2
  on the PS2, which nothing tried reproduces.

The burst's echoes are compared up to the earlier of the two sides' reads of the rings, which
show the read as the first long silence after the response.

## The IRQ

The `irq` suite sets an IRQ address, turns attribute bit 6 on, and watches the IRQ flags at
0x7C2 with NAX, every half sample, through a voice's reading, transfers and the reverb, with the
IOP's interrupt for the SPU2 masked (see [the probe and the network](#the-probe-and-the-network)).

- **A voice reads a halfword a sample after NAX moves to it,** and the IRQ address is raised
  then: NAX moves on every 4 samples at pitch 0x1000, and the flag sets a sample after it
  reaches the address. Moving into a block, NAX skips the header, and the header is read with
  the block's first halfword. Keyed on, a voice reads the header and the first halfword at
  once. The emulator had raised it as each halfword was taken into the decoder, three samples
  later, and the header with the previous block's last halfword.
- **Any voice raises it,** released or muted, as voices never stop, and either core's IRQ
  address watches both cores' voices: core 1's flag is bit 3, core 0's bit 2.
- **A data port write raises it at the address written and the one after,** where the
  transfer goes next: a single halfword written just before the address raises it, and a write
  ending two before doesn't. A DMA read raises it only where it reads.
- **The reverb raises it as it writes its work area, never as it reads.** With attribute bit 7
  off, the reverb still reads, and never raises it.
- **The flag stays until bit 6 is cleared,** whatever else is written; hits while bit 6 is off
  aren't remembered.
- **Bit 4 of 0x7C2 comes and goes** on the console, set and clear in turn with no IRQ involved,
  by no rule found yet. The suite compares only the cores' bits.

## AutoDMA

The `autodma` suite starts transfers of 2, 3 and 6 blocks to core 0, and 3 and 6 to core 1
through IOP DMA channel 7, as libsd's `sceSdBlockTrans` does: the attributes' transfer mode
cleared, the transfer address 0, AutoDMA on, and IOP DMA channel 4 from memory in pieces of 16
words. Each block is 256 left samples then 256 right, marked so that where each lands shows, and
the probe notes when the channel had taken each. Core 0's input is heard through its output, but
core 1's master volume stays 0. Both cores behave the same.

- **A block goes in each time the core finishes playing half its buffer,** every 256 samples
  (5.33 ms), into the half just played: left samples at 0x2000 or 0x2100, right at 0x2200 or
  0x2300. None is taken up front: the first waits for the next half's end, 0.7 to 4.2 ms after
  the start. The emulator took two at once.
- **The core plays from the same position as without AutoDMA**, the rings' position, which runs
  on whatever AutoDMA does; the emulator reset it when AutoDMA was written.
- **What's played stays in the buffer.** The emulator zeroed each sample as it played it, so
  that an underrun would be silent; on a PS2 the old block plays again.
- **With the transfer address left at 0x2400**, before the probe set it as libsd does, each
  block landed 32 halfwords early, its first 32 left samples at the end of the other half's right
  side. Measured once, not modelled: libsd always sets it to 0.

## Core 1

The `core1` suite watches a voice of core 1, which games read hundreds of thousands of times,
through a loop, an end without repeat and an attack, and both cores' STATX and the IRQ flags at
rest. It all matches what the suites measured on core 0.

## What games use

The census, over the games' recipes, says which of these matter: nearly every voice keyed on is
sent to the reverb, with reverb on in both cores; NAX is read hundreds of thousands of times on
core 1, as a game follows a stream, and ENVX more than a million; IRQs come from voices' reads on
core 1; AutoDMA is used on both cores. No game uses noise or volume sweeps, and pitch modulation
was seen four times. Core 1's attributes always have bit 0 set.

The BIOS's menu, *observed*, plays on core 1, keying on voices across both halves of `KON`, and
its effect volume climbs from 0 to 0x13D2 over a second, so part of its swell is the reverb.

## Open

- **Attribute bit 0,** which every game sets on core 1. The rings hold core 1's voices mixed, not
  its external input or its output, so its effect could only be heard, and the probes keep the
  console silent.
- **Whether attribute bit 15 silences a core's input.**
- **Bit 4 of the IRQ flags at 0x7C2,** which comes and goes with no IRQ.
- **The reverb's occasional -2** around a burst, where the emulator leaves -1.
- **The Gaussian table's entries one by one,** one or two of which may differ by one.
- **Pitch modulation's timing,** measured once and a few samples off (above), and **noise and
  sweeps,** which are psx-spx's, unmeasured.
- **The transfer address of 0x2400's early blocks,** measured once, not modelled.
