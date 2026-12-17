# Discoveries

Things that surprised us while building this emulator, kept as a companion to
the Sony manuals and [ps2tek](https://psi-rockin.github.io/ps2tek/). Newest
entries go at the end of each section. What's known of a part, surprising or not,
is in its own document, such as [iop-hardware.md](hardware/iop-hardware.md); an entry here
tells the story and links there.

Each entry says how it's supported:

- **Measured:** on a console, by a probe in `tests/hardware`.
- **Observed:** seen in a trace, in the BIOS image, or on screen.
- **Manual:** stated in a Sony manual.
- **ps2tek:** stated there.
- **Recalled:** from memory of how other emulators behave, so it's the weakest
  evidence and needs confirming.

Anything but a measurement shows only that the emulator and the BIOS, or a game,
agree with each other.

## Booting the BIOS

### The BIOS narrates its own boot

*Observed.* Writes to `KPUTCHAR` at `0x1000F180` spell out console text, each
preceded by a status read of `0x1000F130`. We dropped them for a long time.
Decoding them turned a silent failure into this:

```text
# Initialize memory (rev:3.63, ctm:393Mhz, cpuclk:295Mhz detected)
# failed to initialize memory: InitRDRAM returned -14
```

**Lesson:** wire up a machine's debug output before anything else that's hard
to diagnose ([ee-hardware.md](hardware/ee-hardware.md#registers-no-manual-names)).

### The BIOS measures the CPU clock against H-blanks

*Observed, ps2tek.* The boot spins on `T0_COUNT` and reports `cpuclk:295Mhz detected`: it times
the CPU against H-blanks, so the timers, guest time and the line rate have to agree
([ee-hardware.md](hardware/ee-hardware.md#count-and-the-clock)).

### `InitRDRAM`'s failure had nothing to do with RDRAM

*Observed, ps2tek.* The obvious suspect was the memory controller. An instruction trace showed the
-14 came from a lookup of `D_ENABLER`, a DMAC register that doubles as the chip's identity, in a
table of revisions; reading zero finds nothing
([ee-hardware.md](hardware/ee-hardware.md#identity-and-reset)).

### Failure in early boot is a tight loop on purpose

*Observed.* After the init routine returns a negative value, the boot code
branches to `0xBFC00928`, which jumps to itself. A run that "keeps going" for a
billion cycles without a fault can be parked there from the first hundred
million. **Lesson:** check where the time went, not only that nothing crashed.

### The kernel needs the vector units before the IOP

*Observed.* It reads IOP RAM early, so we expected the IOP to be its first hard
dependency. Those reads tolerate zeros. The first real stop was in
`Initialize VU1`, on COP2 instructions.

### The kernel clears VU1 through VU0

*Observed, Manual.* In `Initialize VU1`, the kernel loads `VI1` with `0x421` and
runs `VISWR` in macro mode. VU addresses count quadwords, so that's byte
`0x4210`, far past VU0's 4 KB memory. VU0's data space has a window onto VU1's
registers at `0x4000`–`0x43FF`, and `0x4210` is VU1's `VI01`. So one vector unit
is resetting the other's registers with ordinary store instructions
([vu-hardware.md](hardware/vu-hardware.md#the-units)).

### The kernel finishes its own setup without the IOP

*Observed.* The EE kernel initialises the GS, INTC, timers, DMAC, VU1, VIF1, GIF,
VU0, VIF0, IPU, FPU, memory and scratchpad, then prints its banner, all with
nothing running on the IOP:

```text
# Initialize Done.
EE DECI2 Manager version 0.06 Feb  7 2002 16:41:20
  CPUID=2e20, BoardID=0, ROMGEN=2002-0207, 32M
```

Only then does it start DMA channel 5 (SIF0) and poll `0x1000F230`, where it
really does wait for the IOP. The VIF, IPU and SIF registers it touches on the
way read as zero. `CPUID=2e20` is simply our placeholder `PRId` printed back, so
it confirms nothing.

### One BIOS image boots both CPUs

*Observed, ps2tek.* The EE and IOP both start at `0xBFC00000`, in the same ROM,
and the first thing the code does is read `PRId` to find out which CPU it's
running on. Starting a bare R3000 core at the reset vector, with only `PRId` set
differently, sent it down the IOP path with no other help. It ran into IOP RAM,
and the EE moved past its SIF wait as soon as the flag registers existed.

### Boot uses SMFLAG as a staged handshake

*Observed, ps2tek.* After the IOP appears, the EE reads `SMFLAG` as `0x10000`,
then stays polling it. ps2tek gives `0x10000` as "SIF hardware initialized", and
`0x20000` and `0x40000` as later stages, so a flag register carries the boot's
progress between the two CPUs.

## EE core

What's known of the EE's core is in [ee-hardware.md](hardware/ee-hardware.md); these are the
surprises on the way.

### `INT0` and `INT1` are swapped in the manual

*Manual vs ps2tek, then measured.* The EE Core User's Manual's Cause table puts INT0 on IP3 and
INT1 on IP2; ps2tek has them the other way. A console sides with ps2tek: INT0 is IP2, bit 10
([ee-hardware.md](hardware/ee-hardware.md#interrupts)).

### Cause's top bits are set from reset, and CE sticks

*Measured,* 2026-12-03. ps2mcp's notes had a crash on the console reading Cause as
`0x70008008` where the emulator gave `0x00008008`. A probe with its own handler for every kind
of exception found the difference at the very start: Cause holds BD2 and both bits of CE from
reset, `0x7000xxxx`, before the program has done anything. CE then changes only when a
coprocessor is unusable, to that coprocessor's number, and keeps it through every exception
after, though the manual defines it for that exception alone. COP3's opcode doesn't count: it's
a reserved instruction. The emulator already kept CE that way and only lacked the reset value
([ee-hardware.md](hardware/ee-hardware.md#cause-at-an-exception)).

The probe takes the kernel's exception handlers for itself, and ps2mcp, whose loader traps its
own writes to the GS's display registers, couldn't get the EE back afterwards: the console
needed its button.

### The breakpoint registers don't need their trigger bits

*Measured,* 2026-12-03. ps2mcp's debugger is built on the EE's breakpoint registers, which the
emulator took writes to and did nothing with. A probe of 55 tests found three things its
notes and the manual's names wouldn't lead to. ITE and DTE, the "trigger enable" bits, change
nothing: the exception comes with them clear. A data breakpoint compares the instruction's
own address, base plus offset, and knows nothing of the access's width, so a doubleword load
passes a breakpoint on its upper half. And a load caught by its value is caught late, as the
notes said, but by a different amount in a delay slot: before the third instruction after it
in a straight line, and before the very next after a taken branch's delay slot
([ee-hardware.md](hardware/ee-hardware.md#the-breakpoint-registers)).

The console's history shows in Cause: CE keeps the last unusable coprocessor's number and
BD2 and EXC2 the last second-level exception's, across programs, since ps2link's reset doesn't
reset the EE. The Cause probe's first recording had them in, and would have differed on its
next run; both probes now leave out what isn't theirs.

## Floating point

The FPU's rules are in [ee-hardware.md](hardware/ee-hardware.md#floating-point), the VUs' in
[vu-hardware.md](hardware/vu-hardware.md#arithmetic).

### An exponent of 255 is an ordinary number

*Manual.* The FPU has no NaN or infinity: an "infinity" bit pattern multiplies like any other
value, except in the `MADD` family ([ee-hardware.md](hardware/ee-hardware.md#floating-point)).

## GS and video

What's known of the GS is in [gs-hardware.md](hardware/gs-hardware.md); these are the surprises on
the way.

### A sprite can overwrite its own texture

*Observed.* A textured sprite came out flat red with a gradient along the top.
The texture sat where the Z buffer was, so drawing replaced the texture's texels
with depth values as it went. The emulator was right, and our program was wrong.

## IOP and SIF

What's known of the IOP's hardware is in [iop-hardware.md](hardware/iop-hardware.md); these are the
surprises on the way.

### The BIOS boots a browser across two CPUs before any graphics

*Observed.* With the DMA and interrupt path in place, the EE asks the IOP over
SIF to load `rom0:OSDSYS`. The IOP reads the ELF out of ROM and reports
`start address 0x100008`, and then it reboots itself. All of that happens before
anything is drawn.

### One missing reset value stopped the whole handshake

*Inferred.* The first SIF1 packet arrived and its channel finished, but no interrupt followed:
the IOP DMAC's `DMACINTEN` gates every channel's interrupt, the BIOS never writes it, and nothing
gives its reset value. Starting it at 1 let the boot go on
([iop-hardware.md](hardware/iop-hardware.md#booting-and-the-sif)).

### OSDSYS only opens a pad it's told is connected

*Observed, by reading the code in RAM.* OSDSYS polls a pad only when PADMAN says the slot is
connected, which hangs on MTAPMAN's answer about a multitap, so a wrong multitap answer stops a
plain pad with no error anywhere
([iop-hardware.md](hardware/iop-hardware.md#whether-a-pad-is-polled-at-all)).

### SIO2's status has to be ready as soon as the start bit is set

*Observed.* SIO2MAN reads `RECV1` to `RECV3` straight after writing the start bit. Status given
at the end of a transfer read as zero, "everything answered", so MTAPMAN believed in a multitap
with no slots and a plain pad was never polled ([iop-hardware.md](hardware/iop-hardware.md#sio2)).

### First-run setup needs no memory card

*Observed.* From a cold boot, five Cross presses go through the language screen,
User Preferences and a settings message to the main menu, with memory cards
reported absent. The settings go through CDVD S command `0x42`, and with them saved
by `--config`, a boot reaches the menu with no presses.

### OSDSYS's entry point is a good place to start a program

*Decision.* The kernel reports `start address 0x100008` as it launches OSDSYS, with
the machine fully set up. A breakpoint there loads an ELF and starts it instead, at
about the same state OSDSYS would have. The IOP hasn't been through OSDSYS's own
reboot at that moment, so a program that depends on those modules may differ.

### A program can exit back to the Browser

*Observed.* After 3 billion cycles, `vsync.elf` shows the Browser's "No data"
screen. It looks as if the sample ended and the kernel went back to OSDSYS, which
also shows that entering the Browser works without a memory card.

### `li $0, n` marks every IOP import

*Observed.* A linked import stub is `j function` with `li $0, n` in its delay slot, an
instruction that does nothing and appears nowhere else, so catching it finds every call between
modules. That's how `host:` is served
([iop-hardware.md](hardware/iop-hardware.md#watching-the-iops-software)).

### Retail BIOSes have no `host:` device

*Observed.* gsKit's samples expect a debug station's `host:` device, which a retail
BIOS doesn't have, so they stayed black rather than failing visibly. The files they
want, such as `bigtex.bmp`, `fhdbg.jpg` and `dejavu.bmp`, come from gsKit itself.

### Reading the guest's own code beat guessing

*Observed.* Four theories about the pad were wrong, including a blocked thread, an
EE-side wait and a CDVD fault. Dumping RAM, profiling per instruction and
disassembling padman and mtapman found the real path, and the register log settled
it in one run.

### A start bit outranks the reset bits in `SIO2_CTRL`

*Observed.* SIO2MAN starts a transfer with `0x3BD`, its reset bits set too. Taking them as a
reset threw away the bytes DMA had just queued, so every controller command went out empty, while
the language screen looked fine throughout ([iop-hardware.md](hardware/iop-hardware.md#sio2)).

### A disconnected peripheral still has to answer

*Observed.* After `rmreset start`, the IOP spins on `RECV1` for an infrared port's answer while
it reads zero. Nothing plugged in isn't the same as no hardware: it answers `0x1D100`
([iop-hardware.md](hardware/iop-hardware.md#sio2)).

### CDVD's S status inverts "no data"

*Observed.* Bit 6 of the S status means *no* result, so an unmapped register reading zero said a
result was always waiting, and the IOP drained it forever
([iop-hardware.md](hardware/iop-hardware.md#the-cdvd)).

### The browser's first drawing request is VIF1

*Observed.* With the SPU registers in place, a long boot starts DMA channel 1
after probing `rom1:DVDID`. That's the first time OSDSYS has asked for graphics
hardware, and it goes through the vector path rather than straight to the GIF.

### The SPU2 sits at the PlayStation's address until its bus register is written

*Measured,* 2026-12-03, through ps2mcp. `iop-timing`'s read of the first core's attributes at
`0xBF90019A` reads normally when the console was started by ps2link, and raises a data bus error
(Cause `0x1000001C`) when it was started by ps2mcp, which resets the IOP with an empty argument
and loads only the network's modules, so no sound module has run. In that state the bus
register at `0xBF801404` reads `0x1F801DA8`, inside the PlayStation's SPU's addresses. Writing
`0xBF900000` to it, the first write of PS2SDK's LIBSD's setup and nothing else, makes
`0xBF90019A` and the second core's `0xBF90059A` answer; the register reads back `0x1F900000`.
`0xBF900800` still faults, with `0xBF80140C` at `0x1F400010` where LIBSD writes `0xBF900800`:
that second write wasn't tried. The emulator has neither the bus registers nor bus errors on
the IOP, and answers at `0xBF900000` from reset. Under ps2mcp the faulting read hung the console
when the module was loaded by an EE program: 8,192 faults, each printed by PS2SDK's ioptrap in
the exception's own context.

### The SIF's latency hides behind the IOP

*Measured,* 2026-11-20. With the IOP's timing modelled, the reference's latency from the IOP to the
EE was swept against `sif-probe`'s round trips, to fit it at last. They didn't move: from 8 EE
cycles to 1,024, the SIF command took 6,006 cycles each time. The IOP may run up to the latency
behind the EE, so a reply sent while behind arrives about when the EE gets there, however long
the latency; only past about 2,000 cycles does it show. So the probe can't fit it, and 512, where
the reference is fastest without stretching the round trips, stays
([iop-hardware.md](hardware/iop-hardware.md#round-trips-from-the-ee)).

## Vector path

What's known of the vector units is in [vu-hardware.md](hardware/vu-hardware.md), and of the VIFs in
[vif-hardware.md](hardware/vif-hardware.md); these are the surprises on the way.

### The first picture was the language screen, shown twice

*Observed.* OSDSYS's first frame through the vector path was the first-run
language screen, with two copies stacked. The second copy was the other double
buffer: in interlaced FRAME mode, each buffer line fills two lines of the woven
picture, so reading 448 lines ran on into the next page
([gs-hardware.md](hardware/gs-hardware.md#memory-registers-and-display)).

### The language screen's cost is the GS, not the EE

*Observed.* Stack samples at the language screen put 38 of 40 in `draw_sprite`,
mostly reading textures, while the EE sits in an idle loop. Samples of `pc` at
`--progress` looked like an EE problem, because they only showed where it waits.
Skipping idle loops alone changed almost nothing. Page tables for swizzling, then
`-O3` and link-time optimisation, took about 57 seconds per billion cycles down to
about 35, with every frame hash unchanged.

### Both CPUs' idle loops are trivially safe to skip

*Observed.* The EE kernel spins over six `NOP`s and a branch, and the IOP runs a
jump to itself. Neither touches state, so each can spend its slice at once. That
leaves about 64 cycles per slice, not free: both CPUs still take turns.

### An integer load with several fields ORs them, and leaves w out

*Measured,* 2026-11-20. What ILWR does with its address register as its destination had been left
open, the emulator reading the address again for each field in DEST so that one field's load moved
the next's address. A console reads it once, so that question has no answer to find; but with
several fields named it doesn't keep one of them either. It ORs the x, y and z fields' low halves
together, and takes w only when w is named alone
([vu-hardware.md](hardware/vu-hardware.md#integer-loads-with-several-fields)).

### Fifty-two tests that all started in the same place

*Measured,* 2026-11-20. Every VIF test had put its UNPACK's code at a quadword's start, so its data
began one word in, and a V2-32's X and Y never shared 64 bits. The emulator had made that the
rule, a V2-32's W always 0, and all 52 tests agreed. A suite whose data starts on a quadword shows
a PS2 giving W its Y there, as the documented rule says
([vif-hardware.md](hardware/vif-hardware.md#the-fields-a-vector-hasnt-got)). **Lesson:** vary where
a test's data falls, not only what it holds.

## Building the emulator

### Syncing on reads isn't enough

*Observed.* A process can already be up to a time slice ahead, so a reader could
see a write from its own future. Both sides have to sync before touching shared
state, which is a strong reason to use timestamped channels instead.

### A running process's time limit can go stale

*Observed.* Twice, in two forms. A process that wakes another, or schedules an
event, must shorten its own limit. Later, the interpreter ignored shortened
limits because it was mid-batch, and a timer interrupt arrived about 75 cycles
late.

### Device time has to be exact before and after an access

*Observed.* The bus needs a hook on each side of a device access: one before, to
bring guest time up to date, and one after, to pick up any event the device
scheduled. Fixing only the first didn't help, because a timer schedules its
event during the write.

### Fibers make mid-instruction suspension trivial

*Observed.* A load that hits a device can suspend the EE halfway through an
instruction with no special handling. That's the payoff for choosing fibers over
coroutines.

### Passing tests don't mean a picture looks right

*Observed.* All the tests passed on the broken textured sprite above, and on a
translucent overlay that came out as a dark shadow because of a reserved blend
selector. Looking at the frame caught both. Now frames are checked by eye before
their hashes are stored.

### Stored frame hashes pay off quickly

*Observed.* The first hash caught a real behaviour change within one commit, the
`Q = 0` entry above.

### First-pass success deserves suspicion

*Observed.* When all the test programs passed first time, a deliberately broken
copy confirmed the harness could actually report `FAIL`.

### The GS interrupt is a level, not an edge

*Observed.* gsKit's `hires` and `coverflow` samples sat idle forever: they unmasked an interrupt
whose flag had been set long before, and waited. Raised only when a flag was newly set, it never
came; the line follows `CSR & ~IMR`
([gs-hardware.md](hardware/gs-hardware.md#memory-registers-and-display)).

### High resolution by racing the beam

*Observed.* gsKit's `hires` writes `DISPFB` once, then redraws slices of the buffer from
h-sync interrupts while it is being scanned out, in three passes at lines 0, 192 and 384.
Each line is only correct when the beam reaches it, so no single moment of VRAM holds the
picture. Composing a frame at one instant shows bands of stale drawing, so frames are now
built line by line as the beam passes
([gs-hardware.md](hardware/gs-hardware.md#memory-registers-and-display)).

The start of the picture matters too. gsKit's targets count h-syncs from v-sync, and the
picture begins at `DISPLAY`'s DY rather than straight after blanking. Starting a few lines
late left one corrupt row above a pass boundary, because the next pass had already begun.

### Memory card replies were read out of the BIOS

*Observed.* What I remembered of the card protocol put the `0x2B` acknowledge at index 1.
SECRMAN and MCMAN in the ROM show otherwise, and later a console agreed but for three details
([iop-hardware.md](hardware/iop-hardware.md#the-memory-card)).

### The SIO2 queue stops at the first empty slot

*Observed.* SIO2MAN doesn't clear the queue. Running all 16 slots reran stale commands, whose
missing peripherals set `RECV1`'s high bits, and SECRMAN rejected a transfer the card had answered
correctly ([iop-hardware.md](hardware/iop-hardware.md#sio2)).

### A disc's key spells out its boot program

*Observed.* OSDSYS rebuilds a name such as `SLUS_123.45` from the disc key's bits, to compare
with `BOOT2` in `SYSTEM.CNF`, so a disc can't boot `MYGAME.ELF`, and an image's key has to be
worked out from that file ([iop-hardware.md](hardware/iop-hardware.md#booting-a-disc)).

### OSDSYS reads the disc type from the EE

*Observed.* The drive looked ignored, until a warning showed OSDSYS reading `0x1F40200F` on the
EE's bus: the drive's registers are on both ([iop-hardware.md](hardware/iop-hardware.md#the-cdvd)).

### A DVD's path table is at a fixed sector

*Observed.* On a DVD, CDVDMAN ignores the volume descriptor and reads the path table at sector
257, so a homemade image boots as a CD and not as a DVD until one's there
([iop-hardware.md](hardware/iop-hardware.md#booting-a-disc)).

### SPU2 status and the BIOS's sound drivers

*Observed.* The `SPU:T/O [wait (reset)]` messages came from answering `STATX` with bit 7 always
set: disassembling LIBSD and CLEARSPU showed three separate waits on it. And `ATTR` bit 14
unmutes, as on the PS1: read as a mute bit, it gave a perfectly silent run with every voice keyed
on correctly ([spu2-hardware.md](hardware/spu2-hardware.md#status-and-attributes)).

### Halfword writes to IOP DMA registers

*Observed.* CLEARSPU writes a channel's `BCR` as two halfwords, and keeping only the last one
read as a 12 MB transfer. Channel registers now merge partial writes
([iop-hardware.md](hardware/iop-hardware.md#dma)).

### How the BIOS's sound starts

*Observed.* The menu's swell is partly its reverb, whose registers keep the PS1's order and
presets' shape, so the PS1's formulas went in first. They ran at half rate with plain averaging,
which a console later replaced with PCSX2's filters
([spu2-hardware.md](hardware/spu2-hardware.md#reverb)).

### The IPU's first half

*Observed.* The EE User's Manual corrected several guesses about the IPU: BDEC reads the coded
block pattern from the stream, every command interrupts as it ends, and CSC truncates each product
before adding. It leaves MPEG-2's tables to the standard, so they were written from memory, and a
test that they're prefix free and fill the code space found one real error, in table B-15
([ipu-hardware.md](hardware/ipu-hardware.md#the-manual-the-tables-and-real-software)).

### Checking the IPU with real software

*Observed.* FFmpeg's tables agree with every one written from memory, and PS2SDK's `libmpeg` plays
a test stream through the IPU unchanged. Two things looked like faults and weren't: `libmpeg`
shows a picture only when the next one arrives, so a single-picture stream stays black; and the
first predicted picture hung on DMA channel 9, which had no peer
([ipu-hardware.md](hardware/ipu-hardware.md#the-manual-the-tables-and-real-software)).

*Observed.* The quantiser matrix seemed to be indexed by position in the scan, as PCSX2 does, not
by position in the block as the standard says. A console showed otherwise; see "The IPU's
alternate scan, and samples past 10 bits".

*Observed.* The sample opens `host:/test.bin`. The leading slash made the path absolute,
so the `host:` device refused it. Both spellings now mean the served folder.

### Where the time goes

*Observed.* `perf` over the BIOS, gsKit samples and `libmpeg` showed the IPU at about 1% and
the SPU2 at about 0%, against expectations. GS pixel work takes 76 to 84% of screens that
draw a lot. On the others, the EE's `translate` took about 19%, because every fetch repeated
the whole check. Scheduling and fiber switches take 1 to 11%, so threading isn't the first
thing to try.

*Decision.* Each draw looks up its surfaces' page tables once, and pixel access is inline in
`VramSurface`. The interpreter remembers the last page for each kind of access. The mode
bits and ASID are part of what it compares, so that no write to `Status` can be missed, and
only TLB writes need a counter. Together these took `coverflow` from 82 to 60 seconds and
`basic` from 64 to 46 for 3 billion cycles, with unchanged frame hashes. The earlier figures
were taken under `perf`, so the real gain is a little smaller.

*Unknown.* None of these workloads uses VU1 much, so its cost in a real game isn't known.

### Saving the machine

*Decision.* Events are registered handlers with one number as an argument, so the scheduler
can save its own queue, and sequence numbers keep events at the same time in order. Each
device has one `serialize()` that runs both ways, and `MachineBuilder` finds it by itself,
so a device that doesn't define one is skipped silently. The round trip is the check for
that: an overlooked field shows up as a different hash.

*Decision.* The EE and IOP only ever hold state on their stacks mid-instruction. Saving runs
on to a point where both are at the top of `main()`, and resuming starts `main()` afresh, so
fibers never need saving. No process blocks on a channel in this machine, and saving
refuses if one does.

*Observed.* A state is 47 MB. It holds the BIOS and whatever a game has in memory, so states
stay in `build/` and are never committed. Files in use through the `host:` device aren't
saved, so a state taken while a program has one open won't resume properly. Scripted
presses before a state's time are ignored.

### The first game, and a channel that doesn't exist

*Observed.* Sega Genesis Collection boots to its own loading screen, then reboots the IOP
with modules from its disc and waits forever in `SifInitRpc`. The EE was waiting for a reply
the IOP never sent, because the disc's `sifman` reads `0x1F801560` before starting SIF0, and
skips the transfer if it isn't zero. The BIOS's `sifman` doesn't seem to check it, so no boot
ever showed this. That address is a thirteenth "new" channel, one past our array, so the read
ran off the end, and writes there could have corrupted the registers after it.

*Decision.* The block reads as zero and ignores writes. ps2tek doesn't describe it, so zero
comes from what `sifman` expects ([iop-hardware.md](hardware/iop-hardware.md#dma)).

*Observed.* AddressSanitizer can't catch this kind of overrun, because it stays inside the
object. The IOP console capture watches fixed addresses, so its silence proves nothing:
"Update reboot complete" appeared only once tracing showed it.

### Stopping a DMA channel keeps its tag

*Observed.* The kernel's `SifSetDma` stops SIF1 by writing zero to `D6_CHCR`, then reads it back
and sets `0x184` to carry on. The manual says only `STR` can change while a channel runs, so
the tag survives. We were clearing it, which read as `REFE`, so a chain ended after its data
and before its command packet. Any EE-to-IOP transfer big enough to still be running at the
next `SifSetDma` could lose what followed. The game hung waiting for a reply to a command it
had never really sent ([vif-hardware.md](hardware/vif-hardware.md#chains)).

*Observed.* Several promising explanations were wrong on the way: a sleeping IOP thread, timer
5, `0x1F801510`, and making `TAG` read-only, which the manual contradicts. A busy-looking
game may also just be a menu: the "hang" after this fix was the game's own Autoload dialog,
waiting for a button.

### A circuit that's on but was never set up

*Observed.* Genesis Collection enables both read circuits in `PMODE` but only sets `DISPLAY2`.
`DISPLAY1` stays zero, a single pixel at the origin, and it stretched our frame out to
829x497 with the picture in the corner. A circuit with no size no longer counts.

### A VIF1 channel that runs backwards

*Observed.* Sonic, launched from Genesis Collection, stalled waiting for VIF1 to go idle, with
`0xFFFFFFFF` as its current command. The game sets `FDR` in `VIF1_STAT` and starts channel 1
with direction 0, to read a picture back from the GS. We ignored the direction and fed the
destination buffer to VIF1 as commands. The channel now reads from `HWREG`.

*Observed.* Sonic's freeze at 0:01 was a scripted Start landing in the level, which pauses it.
Check for that before debugging a still picture. A snapshot taken at a press's cycle also
drops that press, so resume from before it
([vif-hardware.md](hardware/vif-hardware.md#the-direction)).

### A full FIFO could lose a tag's VIFcodes

*Observed.* Katamari crashed into a kernel loop soon after entering a 3D scene, with VIF1 reporting
"unknown" commands like `0x3F800000`, which is 1.0. With `TTE` on, a tag's upper half holds
VIFcodes. We updated the channel, then tried to push that half, and a full FIFO threw it away, so
the data after it ran as commands. Only heavy VIF traffic fills the FIFO that way. A tag now waits
until its half fits ([vif-hardware.md](hardware/vif-hardware.md#what-the-emulator-does-besides)).

### What the card shows after a boot

*Observed.* Booting a disc with a formatted card leaves a `BADATA-SYSTEM` folder holding `history`
and `icon.sys`, with mirrored pages in the backup blocks at the end of the card. The BIOS writes
this itself, so it isn't a game save, and "no data" from Katamari afterwards is right. It does
show MCMAN writing and reading a real filesystem: a second boot updated `history` in place, and
the structure parses as expected. Command `0xBF` needs only the acknowledge and terminator.

### The first game save

*Observed.* Genesis Collection's Save Settings wrote a `BASLUS-21542SCORES` folder, with its data,
icon and `icon.sys`, to a card formatted through the BIOS. After a cold boot it skipped its "no
data" dialog and went straight to its intro. Its Yes/No prompts default to No, which blind
scripted presses answer without saving. The zoomed menu seen before Sonic was a frame frozen
mid-transition: the Options screen fits the display normally.

### Drawing on a thread of its own

*Decision.* Primitives go to a drawing thread in order, and the GS waits for it before anything
else touches VRAM. Guest time doesn't depend on the thread: the cost of each draw is still
worked out from its pixel count, just later, when FINISH or anything else needs it. Frame hashes
stayed identical. The waits only happen when they could matter: a display line waits only for
draws that could reach a displayed page, a CLUT load only for draws that could write its page,
and an upload only for draws that could read or write where it lands. Mipmaps could read
anywhere, so they always count as touching everything.

*Observed.* Waiting before every CLUT load and display line gave no speed-up at all. Katamari
waited 22,120 times in 3 billion cycles for CLUT loads, mostly ones that don't load. With the
page checks, Katamari's 3D tutorial runs 14% faster and Sonic 10%. The drawing itself is still
one thread, so this is overlap, not yet parallel drawing.

### Drawing in bands

*Decision.* Each drawing thread owns stripes of 8 rows, dealt out in turn, and draws its rows of
every primitive in order. The rasterizer works out each pixel from the vertices rather than
stepping from row to row, so a band draws exactly the pixels it would have drawn alone, and frame
and Z pixels never share bytes. Threads meet at the end of a segment, and a batch starts a new
segment when a primitive could see another band's work: a texture over pages drawn earlier in
the segment, or a new target over them. A primitive whose frame and Z buffer overlap at
different addresses is drawn whole, alone. `PS2EMU_GS_THREADS` sets the count, which defaults to
the host's threads less two, up to 8.

*Observed.* Katamari's 3D tutorial went from 96 to 57 seconds for 7 billion cycles, about 42% of
real speed, and gave the same frame hash with 1, 3, 8 and 16 threads. Sonic gained 5%, because
little of its time is drawing.

### The clock between domains

*Decision.* Domains run to the same boundary, one window at a time, each on its own thread, and
then meet. Everything that crosses domains happens at the meeting, with every domain paused, in a
fixed order: channel contents, then posted calls, then accesses that had to wait. (The first
order put waiting accesses first; see the graphics domain below for why it changed.) A run therefore
depends only on guest state. `MachineBuilder` works out which domain a port or device is in from
its address, since ports are members of their devices, so links between devices in one domain
stay direct calls, and a machine of one domain runs exactly as before. A cross-domain channel is
an outbox and an inbox, each holding a window's worth at one item per EE cycle.

*Decision.* A device reached from another domain's bus becomes a stand-in that stalls the caller
until the boundary, as the architecture planned. Only processes can stall, since an event can't
wait. A state saved from several domains is taken at a boundary, where nothing is in flight.

*Observed.* Processes that keep state on their stacks, or block on channels, can't be saved,
since saving needs every process parked with nothing on its stack. The CPUs already work that
way, and the clock's tests had to follow suit.

### The IOP on a thread of its own

*Decision.* The SIF registers are the one place both sides poll, so each domain keeps its own
copy. Each copy applies its own side's writes at once and records them with the time, and at a
boundary both records replay over the agreed registers in time order. Replaying all of one side
first would lose a flag the EE set after the IOP cleared it in the same window. A write reaches
the other side at the next boundary, and polling never waits. Every other crossing already had a mechanism: SIF
DMA uses cross-domain channels, the blanks reach the IOP's timers and INTC through links, and the
EE's direct reads of IOP RAM and the CDVD wait for a boundary.

*Observed.* The first try gained only 5% in Katamari Damacy, although the IOP had taken 12% of the
one thread. Each meeting cost about a microsecond, because a worker that finished its window
early spun for only 2,000 loads and then slept, and waking it took longer than a window. Spinning
longer, with `pause`, and a window of 4,096 cycles instead of 1,024 bring the tutorial from
56.9 s to 48.3 s, which is 49% of real speed instead of 42%. Waking only threads known to be
asleep made no difference, since the standard library already skips the system call.

*Observed.* Katamari Damacy's frame after the tutorial was the same with windows of 1,024, 4,096
and 16,384 cycles. A different window changes when crossings land, but the game's picture
doesn't depend on it there. The BIOS menu differs from the one-thread run, as expected.

### The graphics side on a thread of its own

*Decision.* VU1 moved with VIF1, the GIF and the GS, not alone. The GIF arbitrates between PATH1
and PATH2 from VU1 and VIF1 and PATH3 from the DMAC, and VIF1's MSKPATH3 must take effect in step
with PATH2's data, so splitting the GIF from VU1 would delay masks against the paths they mask.
PATH3 and VIF1's DMA arrive through channels instead. The EE sees VU1's registers and whether it
is running as they were at the last boundary, and its CMSAR1 and FBRST writes reach VU1 at the
next. A VIF1 download comes back from the GS through a channel, as on hardware, where the
single-domain machine still reads HWREG directly.

*Observed.* Three things went wrong on the way, each worth knowing:

- A cross-domain channel first had the FIFO's own size at each end, and contents move only at
  boundaries, so DMA could carry 16 quadwords per window, about 18 MB/s. Textures arrived late
  and the menu's button icons came out garbled. The IOP's SIF DMA had had the same limit
  unnoticed. Each end now holds a window's worth.
- Boundaries ran waiting accesses before channel contents. The DMAC reports a transfer done as
  soon as its data is in the outbox, so the EE could reset the GIF, a waiting write, and have the
  reset land before the data it had sent earlier. Channel contents and posts now come first, since
  an access that waits is the last thing its process did in the window.
- PS2LOGO waits for the GIF to go idle by polling GIF_STAT up to 16 million times. A waiting read
  costs a whole window, so that loop took minutes of guest time instead of a fraction of a
  second. Status registers that software polls, GIF_STAT, VIF1_STAT and the GS's CSR, now read
  from a view taken at each boundary, as the SIF registers do, and never wait.

*Observed.* With three domains, Katamari Damacy's tutorial runs in 41.2 s instead of 56.9 s on one
thread, 58% of real speed instead of 42%, and boots to it in 473 s instead of 627 s. Its frame
there is the same as with one thread or two.

### The EE JIT

*Decision.* The JIT compiles blocks to x86-64 and gives the interpreter whatever it doesn't
compile, one instruction at a time, so it can start small and still run everything. Integer
arithmetic, shifts, compares, moves and branches are native; loads, stores, multiplies, the FPU,
MMI and the coprocessors go to the interpreter. It keeps guest time exactly as the interpreter
does: cycles are counted before each handed-over instruction, a block runs only if the budget
covers all of it and Count won't reach Compare partway, and it stops after any instruction that
changed the flow, the budget or pending interrupts. So the JIT and interpreter give the same
frames, and every system check doubles as a differential test with `check-system --jit`.

*Decision.* Blocks are found by virtual address and checked against the physical one each time,
since kseg0, kseg1 and the TLB can show one page at several addresses. Code is forgotten when a
write lands on a word a block came from, which the bus reports for watched pages whoever writes,
the EE or DMA. A page that only shares data with code costs a slower write, not a recompile.

*Decision.* Blocks run inside one frame that a small trampoline sets up, and one unwind record,
registered with `__register_frame`, describes it. An exception from a device, or a fiber being
unwound, can then pass through generated code.

*Observed.* The machine destroyed devices in the order they were added, which freed the bus
before the EE. Nothing minded until the JIT's destructor unwatched pages on the bus, and the
crash lost the buffered results of every run. Devices now go in reverse order.

*Observed.* The JIT boots Katamari Damacy to its tutorial in 568 s instead of 627 s, and runs the
tutorial in 54.0 s instead of 56.3 s, ending on exactly the interpreter's frames. That is little,
because the EE is no longer much of the work there: after the JIT, the EE's own code is under a
tenth of the profile, behind drawing, VU1 and the IOP. With `--threaded`, the EE's thread spends
two thirds of its time waiting for the graphics thread, and the JIT takes the tutorial from 41.2 s
to 39.7 s.

### What limits the threaded machine

*Observed.* Profiling Katamari Damacy's tutorial with `--threaded` showed the graphics thread busy
throughout, two thirds of it in VU1 arithmetic and a seventh in the display reading VRAM. Making
the VU's arithmetic a template, so each instruction form gets a loop with no choices left in it,
and building each display circuit's VRAM view once per row instead of once per pixel, left the
graphics thread waiting two thirds of the time, but the run took 40.6 s instead of 41.2 s. The
IOP's thread was the limit underneath it.

*Observed.* The IOP's console capture was a hook called before every instruction, and any hook
also turned off the IOP's idle-loop skipping, so the IOP spun through its idle loop instead of
skipping it. Watching only the three console addresses keeps both: the tutorial then runs in
36.7 s threaded instead of 40.6 s, and 51.7 s on one thread instead of 56.0 s, with every frame
hash unchanged, as skipping an idle loop should leave them. The IOP is still the slowest thread,
with most of its time in the interpreter and a fifth in SPU2 mixing.

*Observed.* The profile misled there. Turning SPU2 mixing off changed nothing, and neither did
windows of 16,384 or 65,536 cycles, so neither the IOP nor lockstep was the limit. Drawing was:
the tutorial takes 54.2 s with 2 drawing threads, 40.2 s with 4, 36.6 s with 8 and 34.6 s with
13. A thread that's waiting for drawing to catch up shows as idle, not as busy, which is why the
domain threads all looked as if they had time to spare. Building each mip level's VRAM view once
per primitive, and skipping the level of detail's logarithm when the texture has one level and
the same filter both ways, bring the tutorial to 35.5 s threaded and 50.3 s on one thread, with
every frame unchanged. Texture reads remain about a quarter of all the work, spread over the
formats, so the next step there is a sampler specialised per format rather than a quick fix.

### Measuring before tuning

*Decision.* `--stats` has the emulator report where host time went: how long each domain ran and
waited, how long meetings took, how long the GS waited for its drawing threads, and how busy those
were. `scripts/benchmark` runs fixed scenes from real games with it. Reaching a scene from a
formatted card by a recipe of presses means anyone with the same discs gets the same scene.

*Observed.* Profiles had pointed the wrong way twice. `perf` showed the IOP's thread busy, but
`--stats` shows it running 3% of the time in Katamari Damacy, since a spinning wait and the
interpreter look alike in a profile. The graphics domain is what Katamari waits for: it runs 79%
of the time, a third of that waiting for drawing, while the drawing threads are each busy only a
third of the time. Disgaea's battle demo and Sonic are different again: their EE runs almost all
the time, so they wait for the EE, not for drawing.

*Observed.* So the JIT, which barely moved Katamari Damacy, matters a lot in those two: with it,
Disgaea's battle demo runs at 35% of real speed instead of 22%, and Sonic at 45% instead of 24%,
with the same frames. Their EE still runs 74% to 91% of the time with the JIT, so what it hands
to the interpreter, loads and stores above all, is worth compiling next.

### Loads, stores and poll loops

*Decision.* The JIT now compiles loads and stores. A small table per translation context maps
virtual pages to host memory, one for loads and one for stores, and an access whose page is
there goes straight to it. Anything else goes to the interpreter as before, which adds plain
memory pages to the table. Pages holding code are left out of the store table, so writes to them
still reach the bus, which forgets the code. Since a block may or may not call the interpreter
on the way, R14 holds the cycles already reported, and every exit hands back the rest.

*Observed.* That made Disgaea slower. Counting what still reached the interpreter showed why:
220 million reads of `INTC_STAT` in two billion cycles, from a loop waiting for vblank, each now
costing a little more. Sonic, running in an emulator on the EE, had the same loop with an early
exit. Both games spent most of their EE time asking whether vblank had come.

*Decision.* Such a loop can be skipped like a loop of NOPs. A read of a status register that only
changes when an event runs, and that reading doesn't change, arms a search for a short backward
branch after it. The loop between must hold only loads, integer arithmetic and forward exits,
none of them carrying a value from one pass to the next, so running it again leaves just what
running it once did. Every load must read memory or such a register. Then, when the branch goes
round, the rest of the slice is spent at once. The interpreter does this, and the JIT lets it
finish any loop it arms, so both engines stay identical. Nothing armed outlives a slice, so a
saved state never needs it.

*Observed.* Every system check kept its hash, and the gsKit samples, which wait for vblank too,
check four times as fast. With the JIT and `--threaded`, Disgaea's battle demo runs at 55% of
real speed instead of 35%, and Sonic at 156% instead of 45%. With one thread, Sonic only reaches
59%, because the IOP's and SPU2's events end the EE's slices often, and a skip only reaches the
end of one.

### Why the GS waited for drawing

*Observed.* Before changing the rasterizer, timing each place the GS waits for its drawing
threads showed that in Katamari Damacy, 4.7 s of 5.6 s was texture uploads. An upload into pages
that queued draws used made the GS wait for all of them, pixel data in hand, 2,436 times in ten
seconds of play. Drawing wasn't slow; the drawing threads were idle two thirds of the time.

*Decision.* Uploads and CLUT loads now queue on the drawing thread, in order with the draws
around them, whenever draws are queued. An upload's pixels gather into a job, and a CLUT load
fills a new CLUT that later draws point at, so the GS thread never needs VRAM for either. The
drawing thread applies one as soon as the draws ahead of it in a segment can't be affected, and
only otherwise draws them first, since splitting a segment for each load made Disgaea, which
loads a CLUT for each sprite, take twice as long.

*Observed.* Then Disgaea waited for scanout instead. `VramPages` was one span from the lowest page
to the highest, so a frame buffer, a Z buffer and a texture far apart covered everything between
them, including the picture on screen. It's now a set of VRAM's 512 pages.

*Observed.* With both, the waits fall from 9.4 s to 1.9 s in Katamari Damacy and from 11.3 s to
1.7 s in Disgaea, and with the JIT and `--threaded` they run at 89% and 73% of real speed instead
of 71% and 55%. Every frame is unchanged, as only the waits moved. Drawing itself is no longer
what either game waits for: the drawing threads are idle half the time.

### What Disgaea's EE still interpreted

*Observed.* With drawing out of the way, Disgaea's EE was the limit again. Of 675 million
instructions, 200 million still went to the interpreter: 95 million COP2 macro instructions,
41 million LQC2 and SQC2, 13 million ADDI, 10 million BC0F and 20 million FPU moves, loads and
stores. Handing an instruction over cost as much as VU0's arithmetic itself.

*Decision.* The JIT now runs COP2 macro instructions straight through the vector units, except
VCALLMS and VCALLMSR, which start VU0 and so depend on time. LQC2, SQC2, LWC1 and SWC1 use the
same fast path as other loads and stores, after checking the coprocessor is usable. ADDI, MTC1
and MFC1 are native, falling back to the interpreter when ADDI overflows or COP1 isn't usable.
A block found again under the same translation no longer translates its address again. BC0F and
BC0T back to themselves are idle loops, since CPCOND only changes when the DMAC does.

*Observed.* With the JIT and `--threaded`, Disgaea's battle demo runs at 85% of real speed
instead of 73%, Katamari Damacy's tutorial at 94% instead of 89%, and Sonic at 171% instead of
154%, with every frame unchanged.

### What Katamari's graphics thread does

*Observed.* Profiles of the release build kept putting most of the graphics thread in the clock's
wait loop, while `--stats` said it ran three quarters of the time. Link-time optimization had
inlined the domain's work into that loop, so `perf` credited it there. Built without it, the
graphics thread's work is 70% VU1 microcode, 12% scanout and 7% the GIF and VIF, and the rest
the scheduler. Katamari Damacy now waits on interpreting VU1.

### What VU1's time goes on

*Observed.* Katamari Damacy runs 155 million VU1 instruction pairs in 4 billion cycles, at about
53 ns each, where four lanes of exact float arithmetic should take nearer 15 ns. A hidden
benchmark, `ps2_tests "[benchmark]"`, times a vertex transform loop on VU1 alone, so changes to
the VU can be measured in seconds. It showed a lower NOP going through two decoders, and every
float operation being a call returning a structure. Skipping lower NOPs and inlining add,
subtract and multiply took the benchmark from 41.9 ns a pair to 26.9 ns.

*Observed.* The game gained little from that, since its programs are dense: 1.7 million of
155 million lower instructions are NOPs. Most of VU1's time in Katamari goes on the upper
instructions' exact arithmetic itself, lane by lane, so a JIT that only removed decoding would
gain little there. Doing four lanes at once, bit for bit as the scalar code does, is what would.

### Four lanes at once

*Decision.* Add, subtract and multiply now have four-lane versions that give exactly what the
single operations give, flags included, and VU arithmetic uses them for whole vectors. With
AVX2, the smaller operand is aligned with per-lane shifts, the leading bit is found by
converting it, alone, to a float, and the special cases blend in last in the scalar code's order.
A test compares both over eight million random operations biased towards zeros, exponent 255,
overflow, underflow and cancellation. Hosts without AVX2 run the single operations.

*Observed.* The VU benchmark goes from 26.9 ns per instruction pair to 19.5 ns, and Katamari
Damacy's tutorial, with the JIT and `--threaded`, runs at 102% of real speed instead of 96%,
with every frame unchanged.

*Decision.* The upper instructions now decode once into a function and its fields, which the VU
core keeps for each address and checks against the word each time it runs, so micro memory can
change by any route without telling anyone. The decoders became tables of small functions,
templated where the old code branched on a constant. That takes the tutorial to 107% of real
speed. What's left in VU1 is spread out: the step around each pair, the operands and flags in
each instruction, and the lower decoder, a third each, so a compiler for whole microprograms is
what would move it further.

### Macros decoded at compile time

*Decision.* A COP2 macro instruction that VU0's arithmetic runs is now decoded when its block is
compiled, and the block calls its function directly after checking COP2 is usable. It neither
faults nor depends on time, so it needs no PC, no cycle count and no way out. Cross-domain
channels also move their contents in one go at a boundary, waking each side once, since every
reader and writer that waits on a channel only waits for some change.

*Observed.* Disgaea's battle demo runs at 91% of real speed instead of 87%, and its EE now runs
about half the time, as its graphics thread does, so neither alone is its limit any more.

### How often the units need each other

*Observed.* Before building M8, temporary counters measured every way the EE touches another
unit in the three benchmark scenes, over ten seconds of each. A burst is a run of reads with no
gap over 2,048 cycles, which would cost one wait, since once a unit has caught up, reading it
again costs nothing.

| Per frame | Katamari Damacy | Disgaea | Sonic |
|---|---|---|---|
| Bursts of reads of the GIF and GS: GIF_STAT, CSR | 1 | 1.2 | 5 |
| Bursts of reads of VIF1 and VU1: VPU_STAT, VIF1_STAT | 18 | 1.2 | 4 |
| Reads of anything the IOP owns: SIF registers, IOP RAM, CDVD | 0 | 0 | 0 |
| SIF0 transfers finishing, from the IOP | 1 | 0.1 | 2.2 |
| Unmasked interrupts from other units | 1 (vblank) | 0 | 1 (vblank) |

*Observed.* So the units barely need each other. The GS could run most of a frame behind: in
Katamari Damacy, half the gaps between reads of it are 4.9 million cycles, a frame. The IOP is
never read at all during play; it talks only through SIF DMA, a transfer or two a frame. Disgaea
reads GIF_STAT 606 times a frame, but all in one burst a frame, seven cycles apart, waiting for
the GIF to go idle.

*Observed.* VU1 is the one real coupling. Katamari Damacy polls `VPU_STAT` in 18 bursts a frame,
a median 6,500 cycles apart, waiting for VU1 to finish before it sends the next batch. The EE
genuinely waits for VU1 there on hardware too, so what M8 can give is overlap between those
points, and the GS and IOP running free beside both.

*Decision.* The GS goes first, as the plan guessed: it needs the EE least, and has no state the
EE reads often. VU1 and VIF1 follow, then the IOP, whose only coupling is SIF0's data arriving.

### Idle until something happens

*Decision.* An idle or polling loop used to spend "the rest of the slice", and the EE or IOP ran
it again wherever its domain's run stopped. Where a run stops is decided by `main` today, and by
how far the other threads have got under M8's clock, so it must not change what happens. An
engine now reports a run that ended in such a loop, and its process waits idle: it moves on in
time without running until an event fires in its domain, it gets a slice ahead of another
process there, or a boundary changes things. Every system check kept its hash, and runs stopped
every billion cycles by `--progress` now match unbroken ones by design.

### A clock without boundaries

*Decision.* M8's clock is built: the EE's domain leads, the others follow, every crossing is a
message carrying its time, and the EE reads another domain by waiting until it stands at exactly
the EE's time. Boundary views and the SIF's two journalled copies are gone. Threaded runs repeat
exactly, saved states resume exactly, and one domain's hashes didn't move. The threaded menu and
disc boot have new hashes, since followers' signals now arrive a lookahead late rather than at
the next boundary; the frames looked right.

*Surprise.* The first version ran threaded Katamari Damacy at 60% where the lockstep clock gave
104%, and the graphics domain's busy time doubled. Each streamed quadword is a message, and
messages waited in a vector that was sorted whole on every arrival and erased from the front on
every delivery. A deque, with a merge only when senders interleave, brought it back to 95%.

*Surprise.* A synchronised read is exact, but each one costs a step of the other domain. gsKit
waits for PATH3 with a loop that reads GIF_STAT and counts to a timeout, which the poll-loop
detector rejects because of the counter, so a threaded disc boot synchronises with the graphics
domain on every pass: about 100 million times in three billion cycles. Letting the EE step the
graphics domain itself, rather than waking its thread, and skipping the lock when nothing has
arrived, brought the boot from twice one domain's time to 1.7 times.

*Decision.* Rather than teach the EE to skip counted loops, which means working out how many
passes remain, a polled status register in another domain answers from a synchronised read up
to 256 cycles old, unless the EE has written to that device since. The threaded disc boot went
from 445 s to 193 s, the same as one domain, and no hash moved: nothing in the system checks
depended on seeing those registers change within 256 cycles.

*Observed.* A loop polling another domain's register, such as SIF's flags, can't hear of a
change there, since nothing happens in its own domain. Such a loop now goes idle for at most
1,024 cycles before reading again, which cost nothing measurable.

### The EE and VU1 take turns

*Observed.* Giving the GS a domain of its own cut the graphics domain's busy time in Katamari
Damacy from 68% to 51%, and gained nothing. Timing the EE's thread showed why: of 25.3 s, it
spent 11.9 s held back because a follower was a lookahead behind, and only 1.7 s waiting at
reads, while the EE's own work (11.9 s) and the graphics domain's (13.3 s) add up to the whole
run. The game kicks VU1 and polls `VPU_STAT` until it's done, so the two barely overlap, as on
hardware. Publishing progress four times per lookahead, letting the EE step held-back followers
itself (the IOP's sleeping thread held it back most often, but waking it wasn't the cost), and a
lookahead four times longer (101% against 94%) each changed little, so they were dropped. What's
left is each unit's own speed, not the clock. VU1 is only about 7.4 s of the 25, so even doubling
its speed would gain about 15%. Decoding each instruction pair once, and gathering the float
flags of all four lanes at once, didn't move the VU microbenchmark (19 ns a pair) beyond noise,
though the profile blamed dispatch and those flags; both were dropped.

### Where one domain's time went

*Observed.* Sorting a profile of each scene by part of the machine (`scripts/profile-scenes`)
showed the EE's JIT running its compiled code for under 7% of the time, while handing over to
the interpreter took far more. Sonic spent 15% finding poll loops, 13% in JIT dispatch and 34%
in the interpreter.

*Decision.* Three fixes, all leaving every frame as it was:

- A poll loop's analysis is kept for each load, with the 33 words around it that the search can
  look at. It was being redone every time a loop came round, translating each word it fetched,
  since a rejection lasted only for its slice and a skipped loop was looked for again on the
  next.
- When a slice has too few cycles left for the next block, the JIT runs the same start compiled
  to 32, 16, 8, 4, 2 or 1 instructions, instead of single-stepping the interpreter. In one
  domain slices are often short; Sonic stepped 170 million instructions that way.
- A run that starts where a poll loop was just skipped re-reads the loop's loads, and if each
  reads what the last pass did, skips the slice without running the pass, ticking Count as the
  pass would. Instruction fetches go through the same load function, which at first filled the
  record and kept this from ever firing.

One domain went from 80% to 127% of real speed in Sonic and from 65% to 83% in Disgaea. Threaded
runs gained little, since there the EE mostly waits for the other domains.

*Observed.* What's left in one domain is spread out. The GS's own work on the main thread is
13–25%: uploads written a pixel at a time, and the picture composed line by line. The scheduler
is 12–16%, VU1 27% of Katamari Damacy, and the EE's dispatch and interpreter still about 40% of
Sonic.

### Uploads and the picture are small

*Observed.* The GS's share of one domain looked large, but it's spread thin. Uploads wrote each
pixel through a queue of bytes, re-reading the transfer registers and building a view of local
memory, with its format's page table, for every pixel. Decoding whole doublewords straight into
pixels, with one view per doubleword, took Sonic from 127% to 133% and left the others as they
were. Building the picture a line at a time costs about as much again, and each of its pixels
is already one lookup and a blend, so it was left alone.

### Slack, not the IOP

*Observed.* In threaded Disgaea the EE spent 15.8 s of 30 held back by a follower more than a
lookahead behind, and almost every time the follower furthest behind was the IOP, though it was
busy only 4% of the time. Putting the IOP back on the EE's thread made every scene slower
(Disgaea 69% against 79%), so the IOP was a symptom. The cause was that every domain ran a whole
lookahead at a time and published only at the end: each one ran while the others, having caught
up with it, waited.

*Decision.* Steps are capped at a quarter of the lookahead, and the lookahead is 8,192 cycles.
A sweep gave, for Katamari Damacy, Disgaea and Sonic threaded:

| Lookahead | Step | Katamari | Disgaea | Sonic |
|---|---|---|---|---|
| 4,096 | 4,096 | 96% | 78% | 174% |
| 4,096 | 1,024 | 96% | 85% | 168% |
| 8,192 | 2,048 | 101% | 90% | 182% |
| 16,384 | 4,096 | 101% | 91% | 185% |
| 16,384 | 1,024 | 97% | 89% | 169% |

Slack of four steps is what matters, and steps much shorter than 2,048 cycles cost more than
they gain. 8,192 gets nearly all of 16,384's gain with half the delay on the followers'
messages, about 28 µs. Every system check kept its hash.

### One machine on any number of threads

*Decision.* The machine is always the four domains, and threads change only how fast it runs:
without `--threaded`, the EE's thread steps the followers itself. The old single domain gave
different frames from the threaded layout, since there a follower's signals arrived a
lookahead late, so there were two references to keep. Now there's one, and a unit test runs
programs on 0 to 3 threads and compares them.

*Surprise.* gsKit's coverflow sample drew its covers wrong in every threaded run since the new
clock, which nothing had checked: its vsync work hangs off the GS's VSINT interrupt, which
reached the EE 28 µs late. Moving the blanks to the EE's side alone didn't fix it; moving
HSINT and VSINT too did, giving exactly the old single domain's frame. The GS's interrupt is now
two lines, the beam's from the EE's side and the rest from the GS, each raising the INTC on its
own rising edge, where hardware has one line. That differs only if the EE clears the INTC
while the other source still holds the line up.

*Surprise.* An EE program that set up a download through the GIF and read it back 600 cycles
later read nothing, for two reasons. The GIF's writes reached the GS a lookahead late, as
messages between followers did; the clock now lets a pair have a shorter latency, and the GIF's
reach the GS in 64 cycles, which is safe because the GS never speaks back. And the GS pushed
every download into a channel to the DMAC as it started, leaving nothing for the GIF's FIFO;
downloads are now read from the GS in step, by whichever side wants them.

*Observed.* A masked PATH3 no longer stalls its DMA channel at the GIF's FIFO: the channel
hands each quadword to the clock as it goes, and can't see the FIFO fill. Credits returned by
the GIF would bring that back, but they'd take a lookahead to return, so a window as small as
the FIFO would slow every transfer to a crawl.

### What the games do in guest time

*Observed.* Host speed can't show a game slowing down in guest time, so `--stats` now counts the
fields whose picture changed. Katamari Damacy and Disgaea show a new picture every field, 59.9
a second; the Sonic scene shows 44.5. None of the three changes its pictures per second or its
last frame when the lookahead goes from 2,048 to 32,768 cycles, so none depends on how promptly
the domains hear from each other; Sonic's rate is its own.

*Observed.* In 7 billion cycles of threaded Disgaea, 204 million messages crossed domains: 86
million from the EE, mostly DMA, and 119 million from the graphics domain, one for each of the
GIF's writes to the GS. Sending them is 9% of the EE's thread, and VU0's arithmetic, through
COP2 macro instructions, is 22%.

*Surprise.* `perf report --comm ps2emu` also counted the domains' threads, which carried the
process's name before renaming themselves, so the EE's thread looked like 80% clock. Matching
the name per sample gives a third waiting, which is what `--stats` says.

*Surprise.* Recording when a disc's program loads, to the cycle, found that runs weren't
repeatable in their detail. The load time moved by a few cycles between thread counts, and
between runs with threads, though every frame and the final state matched. A trace of every
event, message and read across domains, compared domain by domain, led to five things that
depended on where a run stops, which threads decide:

- A process whose slice the run's target cut short lost its turn, so another could run first
  next time. The scheduler now remembers the cut slice and finishes it first, idle or not.
- An idle or poll loop spends the rest of its slice, rounded up to a whole cycle past the
  slice's end, wherever that fell. Processes now go idle from the time they really reached, and
  the scheduler moves them on from there.
- The EE decided whether its idle loop was polling another domain by whether any such read
  happened in the current run, and counted the time to look again from where the run ended.
  Both now come from the loop's own last pass and read.
- A pass of a poll loop that spanned two runs wasn't skipped, because each run forgot the loop
  it had armed, and a run-long memo of rejected loops included rejections that depend on
  registers. The armed loop now lasts until the code leaves it, and goes into saved states; the
  memo keeps only rejections that depend on the code.
- The fast path for unchanged poll loops read their registers at the start of the pass rather
  than at each load. For another domain's register, when it's read matters, so those loops run
  their pass.

Every event, message and read now matches between thread counts, and a unit test runs
programs to the same end in steps from 997 cycles to the whole run at once. The IOP's console is
caught inside a run, so its lines are stamped with the IOP's exact time, including cycles its
interpreter hasn't reported yet.

### Messages in batches

*Observed.* Sending a message took the receiver's lock and pushed onto a vector that taking the
messages in had just emptied, so the next push allocated again; taking them in copied each into
a deque, which delivery then popped. For the graphics domain in threaded Disgaea, messages and
allocation were about two-thirds of its real work.

*Decision.* A domain's messages can't be needed until it publishes a time past them, since no
receiver can run that far before then. So each domain now collects what it sends, per receiver,
without a lock, and hands each batch over in one lock when it publishes, or when the EE reads
another domain. Receivers keep their buffers' room, and walk pending messages by index. Every
event, message and read still matches between thread counts. Katamari Damacy threaded went from
96% to 101% of real speed, Disgaea from 84% to 91% and Sonic from 167% to 176%, and on one thread
from 86%, 74% and 140% to 95%, 86% and 152%.

### Chaining blocks

*Observed.* With chaining, a block that ends at a known address, or at a branch's either way,
calls one helper that makes run()'s checks and jumps straight to the next block, found through
a link kept for that exit. 99% of Sonic's 316 million blocks were entered that way, yet it
gained only 3 to 4%: going back to run() wasn't the cost. The checks are: reporting each block's
cycles to Count and Random, whether an interrupt is due, the next block's length against the
slice, Compare, and the page tables for the translation. Together they're still about a fifth
of Sonic's main thread, and each is a few percent. Fewer, longer blocks, or the checks compiled
into the blocks, would be the next step.

### What one VU instruction costs

*Observed.* Timed alone, one four-lane VU instruction takes 14 ns for MUL, 19 for ADD and 30 for
MADD, which is 70 to 150 host cycles for what the AVX2 code does in about ten. Building operands
whole rather than a lane at a time, so that no wide load waited on narrow stores, changed
nothing. The time is spread over the MAC and status flags, worked out lane by lane for every
instruction, and the integer emulation of the PS2's floats. VU0's macro instructions are about a
quarter of the EE's thread in Disgaea; halving their cost would gain about 5% there, since the EE
also waits on the GS. The larger lever is the one VU JITs use: most flags are overwritten before
anything reads them, so with their liveness known they needn't be worked out at all.

### Fast floats

*Decision.* The vector units' arithmetic now uses the host's SIMD by default. PS2 floats have
no infinities or denormals, so operands with exponent 255 clamp to the host's largest value and
exponent 0 reads as zero, and rounding toward zero, set in the host's float mode, gives the
largest value on overflow as the PS2 clamps. Flags come from the result with a few vector
instructions. Across 2,000 random instructions of every kind it's within the last place of the
exact path, with the same zero and sign flags; underflow is flagged where non-zero operands
give zero, but not for an exact cancellation. `--exact-floats` keeps the bit-exact path, and the
system checks run the BIOS menu both ways
([vu-hardware.md](hardware/vu-hardware.md#what-the-emulator-does-with-this)).

*Surprise.* The host's float mode belongs to the thread, not the fiber, and a process can stop
in the middle of a run. So each process now keeps the mode it left off in, the scheduler and its
events always run in the standard mode, and only VU runs and EE runs set the PS2 one: whichever
thread runs a domain, its float code sees the same mode.

*Observed.* One instruction went from 14 to 30 ns down to 9 to 15, which moved the benchmark
scenes by a few percent at most: the call through a pointer and the flags are most of what's
left, and both are what a JIT removes. The BIOS menu's frame changed, and looked the same.

### Compiling the vector units

*Decision.* Under `--jit` the vector units now compile their microprograms, a block of pairs at
a time. A block runs straight through or ends with a branch and its delay slot, and one that
branches back to its own start goes round natively while a whole pass fits the budget. XGKICK
and the E bit end a block, and the interpreter runs them. Each pair keeps what the interpreter
does: the upper instruction sees Q from before the lower one's division, a lower float result
lands after the upper unless both write the same register, and the I bit loads I. Fast
arithmetic, the integer lowers, and VU1's loads and stores are native; the rest are calls.
A test runs random programs both ways, with both kinds of floats, and compares the whole unit.

*Observed.* A transform pair costs 4.9 ns compiled with fast floats, against 13.1 interpreted
and 19.8 exact: four times faster. The scenes moved less: Katamari's tutorial is at 108% of real
speed on threads and Disgaea's battle at 91%, with the same frames as before. The VU is no
longer most of the work there; its flags, worked out for every instruction whether read or not,
and the slices it runs in are what's left.

### What limits the scenes now

*Observed.* With the VUs compiled, no domain is busy for most of a run: in Katamari's tutorial
the EE runs 55% of the time, the graphics domain 46% and the GS 28%, and a lookahead 64 times
longer changes nothing. Drawing is what's left. The eight drawing threads do 101 s of work in a
22 s run, against 12 s for the EE, and Disgaea's do 120 s. Katamari shades 1.3 million pixels a
frame, nearly six times its screen, at about 31 ns each; Disgaea filters every texel at about 59.
Those threads share the host's eight cores with the domains, so the EE runs slower beside them:
9.4 s with two drawing threads against 12.4 s with twelve.

*Decision.* The software renderer now finds each row's run of pixels from its three edges, rather
than testing every pixel of the bounding box, interpolates only what a primitive uses, and decodes
its registers once per primitive. Every frame is unchanged, and drawing takes 10 to 14% less.
A cache of decoded texels, kept for each thread through a segment, saved only 3 to 5%, so it's
gone: a texel's cost is mostly the call, the wrap and the filter around it, not the swizzle.
Several times faster drawing means many pixels at once, and that is the GPU's job.

### Charging draws by the pixels they cover

*Decision.* A draw now costs guest time by the pixels it covers inside the scissor, counted when
the GS sends it, rather than by the pixels the drawing thread reported writing. `gs/coverage.h`
holds the rules, a row's span from a triangle's three edges and a sprite's rectangle, and the
software renderer draws by the same code, so the two can't disagree; a test holds the count to
what's drawn with every test off. FINISH no longer waits for the drawing thread, since when
drawing ends is known as soon as the draws are sent.

*Observed.* Nothing the guest can see moved: every system check, disc load cycle and scene frame
is the same. The GS finishes its draws long before anything waits on them, so how long each
took hardly matters to these programs.

### No one has the GS's exact rules

*Surprise.* paraLLEl-GS was expected to be the source of the GS's exact rasterizing rules, found
on hardware. It isn't: it interpolates with floats and barycentrics rather than the GS's DDA,
its author writes that it "isn't really aiming for bit-accuracy against hardware" and that GSdx's
software renderer isn't either, and its findings come from debugging games, not from measuring
consoles. An exact, integer reference has to define its own rules, or measure them.

### Measuring the GS on a real PS2

*Decision.* The GS's rules now come from a console: `scripts/gs-probe` draws suites of primitives
on a PS2 running ps2link and in the emulator, and compares what each reads back from VRAM.
[gs-hardware.md](hardware/gs-hardware.md) records the method and everything found, written to stand
on
its own for other homebrew developers ([gs-hardware.md](hardware/gs-hardware.md#how-its-measured)).

*Observed.* Which pixels triangles and sprites cover matched the hardware exactly, in every one
of over 50,000 pixels, so `gs/coverage.h` is right. Gouraud colour and Z don't: the hardware
differs from the exact plane by one in 19% of colour values and 3.6% of depths, in a way that
doesn't depend on the vertices' order or the triangle's place, and that no fixed-point gradient
tried explains.

*Surprise.* ps2client gave up on a console that worked, saying ps2link "accepted the connection
but does not answer": ps2link's console output comes from another source port than commands go
to. `scripts/ps2link` speaks its protocol directly.

### Sprites divide through a truncated reciprocal

*Observed.* On a real PS2, a small sprite's U and V step from its first vertex by the change in
U times a reciprocal of its width truncated toward zero. That rule picks the same texel and the
same bilinear weights as the hardware in every pixel of 256 sprites up to 32 pixels across,
where the exact quotient misses 575: whenever a coordinate lands exactly on a texel boundary,
the hardware falls just short
([gs-hardware.md](hardware/gs-hardware.md#texture-coordinates-on-sprites)).

*Surprise.* It doesn't hold for large sprites at any one precision. Put in the renderer with
24 bits below the point, it moved most of `bigtex`'s 640-pixel picture by a texel, and large
sprites measured on the console showed that's wrong: there, the exact quotient is closer. The
renderer keeps the exact quotient until the whole rule is known.

*Observed.* Triangles interpolate in blocks of 8 pixels lined up with the screen: inside a block
the GS steps by a gradient slightly short of the exact one, and each block starts again from a
more accurate value. [gs-hardware.md](hardware/gs-hardware.md) has the patterns.

### VRAM on the GPU

*Decision.* `gs/vulkan` holds the start of the GPU GS: a Vulkan device with one compute queue,
VRAM as a 4 MB storage buffer in the GS's own arrangement, and a compute shader that carries out
uploads through the same page tables as the CPU's `Vram`, one invocation a pixel. Formats
narrower than a word share words with their neighbours, so they write with atomics. Shaders are
compiled to SPIR-V at build time and built into the executable. The tests run on lavapipe and on
the host's GPU, and hold every format's uploads to the CPU's byte for byte.

*Surprise.* An upload can write the same place more than once, and the last write must win: not
only past 2048 rows or columns, or the end of VRAM, but whenever it's wider than its buffer,
since a row then runs on into the pages of rows further down. lavapipe happened to run the
invocations in order and passed; the RTX didn't. Uploads now go in chunks that can't reach the
same place twice, one dispatch after another: runs of rows within a quarter of VRAM, or single
rows when the upload is wider than its buffer.

### One interpolation for both renderers

*Decision.* A triangle's colour, depth, fog and U and V now vary across it by integer planes,
in `gs/interpolation.h`: each worked out exactly once with 128-bit arithmetic, then kept in
64-bit fixed point with 16 bits below the point, from the top-left pixel of the triangle's
bounds, and clamped to the vertices' range. The software renderer and the GPU's shader evaluate
the same numbers, so they agree in every pixel. It changed the reference's frames by at most one
step a channel, and agrees with the hardware as closely as the doubles did; the frame hashes were
recorded again.

*Observed.* The GPU's first drawing shader, one invocation a pixel walking a batch's primitives
in order, matched the software renderer byte for byte across all of VRAM on its first run: flat
and Gouraud triangles and sprites, with the depth test, in all sixteen pairings of frame and Z
format, on lavapipe and on the RTX, with the validation layers quiet. Setting primitives up on
the CPU with the reference's own code left the shader nothing to disagree about but the per-pixel
steps.

### Textures on the GPU, and two ways for integers to go wrong

*Decision.* Texturing moved to integers in the reference before it moved to the GPU: S, T and Q
each take one exponent per primitive and vary as 31-bit integers at that scale, texel coordinates
come from an integer division by Q in sixteenths of a texel, and the level of detail from Q's
exponent and the top four bits of its mantissa, in sixteenths of a level as TEX1's K is. The
GPU's shader then follows the software renderer function by function: every format, CLUTs, TEXA,
the wrap modes, bilinear filtering, mipmaps and the texture functions. It matches byte for byte
on lavapipe and the RTX, and the reference still agrees with the console as closely as before.

*Surprise.* Slivers, triangles thinner than a pixel, can change a value by billions from one
pixel to the next, past what a 64-bit fixed-point step holds. Small triangles now take each
pixel's exact value from its edge functions instead, which fits 64 bits whenever the doubled area
is under 2^29; only larger ones use the fixed-point plane, whose steps then stay small. Stepping
a quotient and a remainder along each row keeps the exact path from costing a division a pixel.

*Surprise.* GLSL leaves division and remainder of negative integers undefined, and both GPUs gave
a different answer from C++'s. Every division in the shaders now divides non-negative numbers.

*Surprise.* A region clamp or repeat can reach past a texture's size, so a texture can read VRAM
that its pages don't cover, and a batch could read what it's drawing. `texture_pages()` now counts
those textures as able to read anything, which makes the drawing threads split their segments
there.

### The whole pipeline on the GPU, and fog as the console does it

*Observed.* The rest of the pixel pipeline moved to the GPU, step for step with the software
renderer's shade(): the alpha test and its failure modes, the destination alpha test, fog,
blending with PABE, dithering, COLCLAMP and FBA, and lines and points, whose pixels now come from
integer rounding, halves away from zero, rather than lround() of a double. It matched the software
renderer on its first run, on both devices; breaking the blend's shift on purpose failed all 32
configurations, so the test does reach it ([gs-hardware.md](hardware/gs-hardware.md#fog)).

*Surprise.* The console's fog isn't the formula the software renderer had. Measured on rows of
flat sprites, it's (F C + (256 - F) FOGCOL) >> 8: the fog colour weighs 256 - F, and the sum
rounds once. The old ((F C) >> 8) + (((255 - F) FOGCOL) >> 8) matched 18% of channels; this
matches all of them. Blending, both alpha tests and dithering matched the console exactly as the
manual has them.

### Games on the GPU, and where the time went

*Observed.* Wired into the emulator, the GPU's drawing gave the same pictures as the CPU's in
every system check and scene on its first run, but ran Katamari at 16% of real speed. The time
went, in turn, to:

- reading VRAM back through uncached host memory, 19 ms a readback, which cached memory cut to
  well under one;
- copying all of VRAM back and forth around every CLUT load and readback, which tracking the
  pages the GPU drew, and landing uploads in both copies, cut to the drawn pages alone;
- every pixel walking every primitive in its batch, up to a thousand, which binning into 16x16
  tiles cut by a factor of ten to forty;
- waiting for each operation's fence, which recording everything into one command buffer, run
  only when the CPU needs a result, removed;
- setting primitives up and applying uploads on the GS's own thread, which a thread for the
  GPU's work took off it;
- and drawing primitives that sample their own frame on the CPU, which a copy of the pages they
  read let the GPU draw instead.

Katamari's tutorial then ran at 135% of real speed against 113% with the CPU's drawing threads,
and Disgaea's battle at 102% against 85%; Sonic, which draws little, at 179% against 186%. Without
drawing at all, Disgaea would run only 4% faster, so the GPU is no longer what limits it.

*Observed.* Then each flip of the picture waited for the whole frame's GPU work, which had only
been recorded, to run. Starting each batch on the GPU as soon as it's recorded, with sixteen
command buffers taking turns, left only the last batch and the copy back to wait for: Disgaea's
battle went from 102% to 125% of real speed.

*Surprise.* Handing the shader a whole primitive by value, about 900 bytes, was faster than
reading its fields where they lie, by about a third: the compiler does better with the copy.

### What the domains wait for

*Observed.* With drawing on the GPU, every domain still waits about half the time. `--stats`
now says, for each follower, how long its thread waited and for whose time: in Katamari's
tutorial the graphics domain waits for the EE, the GS for the graphics domain and the EE, and
the EE is held because the GS is too far behind. They wait on each other in turn, while the EE's
own work would run the scene at about 250% of real speed. A longer lookahead with short steps
gains only a few percent (136% to 141%), and messages between domains cost about 3% of a
thread, so neither is where the time goes. Inside each domain, the EE spends two thirds of its
working time on instructions its JIT hands back to the interpreter, the FPU, MMI and COP2 macros
among them, and the graphics domain much of its own on VU instructions its JIT calls out for.

### A timeline of the domains, and VU1 polling PATH1

*Decision.* `PS2EMU_CLOCK_TRACE=<file>` makes the clock record every step, wait, hold and read,
with the guest cycles each covered and what bounded each step, as a Chrome trace that Perfetto
opens.

*Observed.* A second of Katamari's tutorial is about 160,000 steps a domain, each at most 2,048
guest cycles and about 2 us of host time, with about as much again spent handing over. Some of
the graphics domain's steps take 50 us for their 2,048 cycles, and while they run the EE is held
and the GS waits. VU1 was why: 1.48 million of its 1.66 million runs a second ended with its
program stopped and an XGKICK waiting for room in PATH1, and it looked again a cycle later, each
time through a scheduled event. It now waits for the GIF to take something, through a new
callback on channels when room appears, and Katamari went from 144% to 154% of real speed with
the same pictures.

*Observed.* Each follower's messages reach the EE a lookahead later, so a longer lookahead lets
the EE run further ahead, at the cost of hearing about the IOP's and the GS's interrupts later. At
32,768 cycles rather than 8,192, Katamari ran at 158%, Disgaea's battle at 145% rather than 129%,
and Sonic at 204% rather than 179%, all with the same pictures. But `check-system --lookahead
32768` booted discs to different pictures, and the CD and DVD images no longer agreed with each
other, so the default stays at 8,192: the boot notices when the IOP's messages arrive.

*Observed.* Putting the GS in the graphics domain, so the GIF feeds it directly, took one
handover out of each round, but left the graphics thread busy three quarters of the time:
Katamari went to 150% from 154%, Disgaea to 130% from 129%, and Sonic to 191% from 179%. It's
not a clear win, and it changes the number of domains every saved state has, so it was left out.

### The GS can't interrupt, so the EE needn't wait for it

*Observed.* In all three benchmark scenes the GS's IMR is 0xFF00, which masks every GS
interrupt, yet the GS was what held the EE back most: 130 ms of every second of Katamari. Only
the EE writes IMR, and it does so through a synchronous write, with the GS standing at the EE's
exact time.

*Decision.* The GS tells the clock whether IMR masks every interrupt it can raise, whenever IMR
is written and when a state loads. While it does, the GS is quiet towards the EE and doesn't
bound how far the EE runs; it tells the clock before letting through an interrupt that
unmasking releases. Nothing the guest sees changes: the system checks give the same pictures,
with the interpreter and the JIT, and states resume exactly. With the JIT, Katamari went from
154% of real speed to 177%, Disgaea's battle from 127% to 173%, and Sonic from 185% to 264%.

*Decision.* Routes between domains that nothing was built to use now carry no messages at all,
so the receiver never waits on the sender: the GS sends only to the EE, the IOP only to the EE,
the graphics domain only to the GS and the EE. Alone, that changed nothing measurable, since
each was bounded by the leader anyway; it stays because a message on such a route is now an
error, as is one from a quiet domain, instead of a silent loss of determinism.

*Observed.* Over two seconds of Katamari afterwards, the EE spends 21% of its host time held
behind the graphics domain, 15% reading the GS and 12% reading the graphics domain. The GS now
runs at the graphics domain's pace, so a read of CSR waits for both to catch up, about 470 us
each.

### Running ahead of the graphics domain only moves the wait

*Observed.* VIF1's interrupt is the only thing the graphics domain sends the EE. Letting the EE run
ahead of it while no VIFcode with its I bit was on its way worked exactly: the EE's side skimmed
VIF1's stream for I bits as DMA sent it, VIF1 counted the interrupts it raised, and the clock
left the graphics domain out of the EE's bound while every one was answered. After each write
to VIF1, or a state loading, the count started over from VIF1's own state, what it held, and
what the clock still held for it, so it needed nothing new in saved states. The EE was never
held by the graphics domain again in any scene, and the pictures were the same. But no scene got
faster: in Katamari, the EE's waits on reads of the graphics domain went from 3.8 s to 6.5 s of
the 13.8 s run, as its holds went from 3.4 s to 0.9 s.

*Observed.* Nearly all those reads are of VPU_STAT, through CFC2, about 2,000 a second of guest
time in Katamari: the game kicks VU1 and polls until it's done. That wait is the guest's own, so
however far ahead the EE runs, it ends up waiting for VU1's work at the next poll. The graphics
domain's work, about 7.2 s of host time in that run, is the critical path. It was left out, as
complexity with no gain, and kept as `experiments/patches/vif-expectations.patch`.

*Observed.* Where the graphics thread's time goes in Katamari: VU1's exact float addition, 15%;
the lower-instruction interpreter, 8%; VIF1's pump, 6%; OPMULA and OPMSUB, 5%; the GIF, 5%;
posting the GIF's writes to the GS, 4%; UNPACK's byte buffer, 2%.

### What the work adds up to, and why the clock can't buy more

*Decision.* OPMULA and OPMSUB worked lane by lane through the scalar float routines, about a
fifth of the graphics thread's samples in Katamari. They now use the four-lane multiply and
subtract the other instructions use, checked against the scalar routines lane by lane, with
flags and stickies, on 20,000 random cases. Katamari went from 177% to 179%: the graphics thread
had less to do, but it wasn't what set the pace.

*Observed.* On one thread, two seconds of Katamari's work comes to 19.7 s: the EE 6.4 s, the
graphics domain 7.0 s, the GS 5.2 s and the IOP 1.1 s. Threaded, the same run takes 13.3 s, where
perfect overlap would be the graphics domain's 7 s. None of the clock's levers closed the gap:

- Running ahead of the graphics domain (above) turned holds into reads.
- Shorter steps for the EE, so that the graphics domain follows it more closely and a read of
  VPU_STAT finds it nearer, halved the reads' waits at 512 cycles and cut them further at 256,
  but the extra steps cost as much: 176% and 153%, against 178% at 2,048. With both, 173% to
  175%.
- Stepping the IOP on the EE's own thread, rather than its own, doubled the holds behind it:
  160%.

The remaining waits are the guest's own: the EE builds a packet, kicks VU1 and polls until VU1 is
done, and VU1's work in between can't overlap the EE's. So what's left is making the work itself
smaller, the graphics domain's above all. Its time is spread out: VU1's lower instructions and the
JIT's calls into the interpreter for every instruction, VIF1's pump, the GIF, and posting each
GIF write to the GS.

### The EE's FPU was mostly its own dispatch

*Observed.* On one thread, Katamari's work was 14% the EE's FPU: the shared function that runs
every COP1 instruction, 5%, the scalar add and multiply it called, 5%, and MADD's handling, 2%.
The JIT calls a function of its own for each FPU instruction, meant to keep only that
instruction's case of the switch, but the compiler kept the whole switch out of line, and the
add and multiply as calls.

*Decision.* The switch and MADD's handling are now forced inline into each instruction's
function, and so are the scalar add and multiply. The FPU fell to 7% of the work, and Katamari
went from 179% of real speed to 194%; Disgaea and Sonic, with less floating point, stayed where
they were. Emitting the FPU's arithmetic in the JIT itself could halve what's left, but that's
3% or so of the work.

*Observed.* The GS composing each scanline on the CPU, `read_pixel` and the beam's handler, is
12% of the work on one thread, and finding the pages each primitive draws to another 3.6%. They
run on the GS's thread, which mostly waits for the graphics domain, so they cost little time.

### The GS's bookkeeping, not its drawing

*Observed.* VU1's JIT already emits its upper arithmetic natively, since host floats are the
default (`--exact-floats` asks for the exact ones): what it leaves to the interpreter is about
3% of the work. Grouped by kind, the largest share of the work on one thread was the GS's, and in
Disgaea's battle its thread was busy three quarters of the time. Of that: queueing uploaded
pixels one at a time, 21%; register writes, 20%; the page sets of each primitive, 17%; and
composing scanlines, 16%.

*Decision.* A page set's range now comes from two shifts of a full set, a word at a time, rather
than setting up to 512 pages one by one. An upload queued behind draws takes a doubleword's
pixels at once, with the position moved past them by arithmetic. Disgaea went from 173% of real
speed to 201%, its GS thread from 73% busy to 58%; the others stayed where they were.

*Observed.* Of the register writes, more than a third was making CLUT loads: a 1 KB CLUT and a
load for the drawing thread each time TEX0 asks for one, which Disgaea does before every
sprite, though most reload what's there. Leaving out a load that repeats the last, with nothing
written since where it reads, gained 2%, and would draw wrong colours if any way of writing
VRAM were missed, so it was left out.

### Composing scanlines in runs

*Decision.* Each scanline was composed a pixel at a time: whether each circuit covered it, a
format switch to read it, and three divisions by 255 to mix it, about 30 ns a pixel and 12% of
Katamari's work on one thread. A line is now each circuit's run of pixels, read with its format
chosen once, then mixed across the row, with alpha 255 and 0 taking one side and the division
done as `(n + 1 + (n >> 8)) >> 8`, which equals n / 255 for every n up to 255 * 255. Katamari
went from 193% of real speed to 203%, with the same pictures in every system check.

*Decision.* That left 9.4% of the work, not the 6% it first seemed, since each pixel's read from
VRAM was still a call of its own, finding its page and switching on the format again. A row is
now read with the page table's row and the format worked out once, and checked against reading
each pixel, in every format a display uses, across page edges. Scanout is 7.4% of the work, and
Katamari went to 208%, Disgaea to 207% and Sonic from 270% to 283%. Composing on the GPU would
save the rest.

### What coarser scheduling could win

*Observed.* Counted over 6.8 s of guest time in Katamari's tutorial: 1.47 million VU1 runs,
830,000 GIF pumps, 808,000 VIF1 pumps, 635,000 EE slices, 490,000 IOP slices, 334,000 EE DMAC
runs and 326,000 SPU2 samples, with 107,000 of each of the four line events. That's about 0.8
million events and 2.2 million messages between domains for each second of guest time. On one
thread, everything that dispatches them, the schedulers' loops and queues, the clock's posting
and delivery, channels and the calls through `std::function`, comes to about a tenth of the
work. That's the most coarser scheduling could win, and it would change when things happen in
guest time, so every system check's pictures would need looking at again.

*Observed.* The rest of the work is spread out, at 2 to 4% a piece. On the graphics thread, VU1's
JIT comparing each block's words against code memory before running it is 3.5%, and UNPACK's
byte buffer 1.9%. Neither is free to remove: the first needs every writer of VU1's code memory
to say so, or a stale block runs, and the second is part of saved states.

### The SPU2's voices, as the PlayStation's

*Decision.* The SPU2's voices took what psx-spx describes for the PlayStation's SPU, which they
descend from: the Gaussian interpolation, pitch modulation, noise and volume sweeps. A console
later confirmed the interpolation, with a change to its rounding; the rest is still psx-spx's
([spu2-hardware.md](hardware/spu2-hardware.md#what-the-emulator-takes-from-the-playstation-unmeasured)).

*Observed.* Each core's state grew by the sweeps and the noise, so saved states from before
don't load, and the benchmark scenes' states were made again. The system checks' pictures didn't
change: nothing in them used noise, modulation or sweeps, and the voices' positions, which the
IRQ address and end flags follow, don't depend on how they interpolate.

*Observed.* Made again, Katamari's tutorial ends on another moment of the King's dialogue, though
Disgaea and Sonic end where they did. Not because of the sound: a state made by the code before
these changes, or before the disc changes, ends there too. The old state was made by an older
build, and a change to guest timing since then altered the boot to the scene, which loading the
old state had hidden. The scene's new frame is recorded. A state made long ago measures
speed, but it only checks the emulator from the point it was saved.

### Seven more games, and the MFIFO

*Observed.* Booted from a fresh memory card for 80 seconds of guest time, all seven new discs load
their programs: Final Fantasy X, Gran Turismo 4 (a dual-layer DVD), Jak and Daxter: The Lost
Frontier, Ōkami, Shadow of the Colossus, and Tekken 5's and Tekken Tag Tournament's demos, raw
CD images through cue sheets, the second one PAL. Ōkami plays its painted opening, and Shadow of
the Colossus reaches its own, slowly. The PAL demo's PS2 logo comes out scrambled, as it would
on the USA console our BIOS is from, which wouldn't boot it at all.

*Observed.* Final Fantasy X stayed black, polling VIF1's TADR against channel 8's MADR. D_CTRL
was 0x9: its MFD field made VIF1 the drain of an MFIFO, a ring buffer at D_RBOR, D_RBSR in size,
that channel 8 fills from the scratchpad and VIF1 follows a chain through. Neither was modelled,
so channel 8, in chain mode, finished at once, and VIF1 ran off the end of its chain.

*Decision.* Channel 8 now follows destination tags in chain mode, as SIF0 does: CNT and CNTS go
on to the next tag, and END stops after its data. With an MFIFO set up, it wraps its MADR within
the ring, and the drain wraps its TADR, and the MADR of data that follows a tag, reading no
further than channel 8 has written. Caught up, the drain waits with D_STAT's MFIFO-empty flag
set, until channel 8 writes again; PCSX2 is the source for the rules. Final Fantasy X now plays
its opening, credits and first scene ([vif-hardware.md](hardware/vif-hardware.md#the-mfifo)).

### A baseline for 3D, from PS2SDK's samples

*Observed.* Gran Turismo 4 plays its opening film, but many frames have wedges of picture in the
wrong place, so whether 3D drawing had ever been right was in question. PS2SDK's draw samples
make a baseline: built with `scripts/ps2sdk-samples`, recorded with `ps2emu --record-gs`, and
played on the PS2 and in the emulator by `scripts/gs-frame`, which compares all of VRAM. The VU1
sample's textured cubes match the PS2's in every byte. The cube matches except at its edges,
which it antialiases with AA1, which the renderer doesn't do. The teapot is off by one step on 3%
of its pixels, the Gouraud rounding that's still unresolved. So depth testing, texturing, VU1 and
blending hold up where tested, and GT4's wedges are something more particular.

*Observed.* Two causes I first gave for the PS2 stopping were wrong, as rerunning showed: the real
one was a read back too large for one DMA. Neither zero-sized transfers nor extra HWREG writes
hang the GS. Those notes in `docs/hardware/gs-hardware.md` say so.

### Gran Turismo 4's wedges, and the COP2 interlock

*Observed.* `--record-gs` now starts a recording with what the GS already holds, every page of
VRAM that isn't zero, as uploads, and the drawing registers, so a frame recorded from a saved
state plays the same on the PS2. Recorded in the middle of Gran Turismo 4's opening film, the
PS2's frames came out with the same wedges as ours, a few hundred pixels apart: the GS wasn't at
fault, the drawing it was given was. Each film frame is one textured quad, a triangle strip of
four vertices, and on some frames the first vertex arrived at (0, 0) with a Q of 0x7F, which is
1.0's exponent alone.

*Observed.* Watching the EE's stores to the packet found the loop that builds the vertices. It
runs each one through a VU0 microprogram: QMTC2.I to load, VCALLMS to start, and QMFC2.I on the
next pass to read the last result. The I bit means the EE waits for the microprogram to end.
The emulator ignored it, and VU0 runs in bursts as time passes, so the EE could read VF1 before
VU0 had written it, and take the vertex's input for its result.

*Decision.* QMFC2, QMTC2, CFC2 and CTC2 with the I bit, and every COP2 macro instruction, VCALLMS
included, now run VU0's microprogram to its end first, as the EE would wait for it
([vu-hardware.md](hardware/vu-hardware.md#the-units)). Gran Turismo 4's opening plays clean, and
nothing else's frames changed.

### Final Fantasy X's characters, and the VU's latency

*Observed.* With Start through its opening, Up and Cross at its title, Final Fantasy X starts a
new game and plays its in-engine opening to the harbour in Zanarkand. But the characters at the
campfire were shattered into triangles, the same with the interpreters, the JITs and exact
floats, while the scenery was right. Most of what's drawn arrives through PATH1, from VU1.

*Observed.* FFX's VU1 code, dumped and disassembled with `dvp-objdump -m dvp:vu`, pipelines its
work around the VU's latency. It issues a DIV, uses its Q seven pairs later while issuing the
next, and the pair after that still expects the first quotient. It reads MAC flags with FMAND
in the same pair as an ADD, expecting the flags of the arithmetic four cycles before. The core
had Q, P and the flags land at once.

*Decision.* Each pair counts as a cycle, Q and P land after their latencies, WAITQ and WAITP wait
for them, and the flag tests see the flags of four cycles before
([vu-hardware.md](hardware/vu-hardware.md#when-results-become-visible)).
FFX's characters are whole, with the JIT and without.

Katamari's tutorial changed too: the rings on the floor, which had ragged edges, are sharp, so it
had been reading Q or the flags early as well. It also slowed from 208% to 178% of real speed,
since VU1's JIT now leaves FDIV, the EFU and the flag readers to the interpreter.

### Final Fantasy X's campfire, and textures that seemed to read everything

*Observed.* Past the opening, FFX's campfire ran at 4% of real speed, on the GPU and the CPU
alike, with the GS waiting on drawing 21 s of every 24. A recording of a second of it, replayed
alone, took 23 s. Nearly all of that was copying VRAM: 226,000 primitives a second each took a
snapshot of all 4 MB and a batch of their own, as primitives that sample their own targets.

*Why.* The test of what a texture could read gave up on mipmaps and answered all of VRAM, which
always overlaps the frame being drawn. FFX mipmaps its scenery. Worked out level by level, from
TEX0 and MIPTBP1 and 2, the replay takes 5 s with the same VRAM, and the campfire runs at 21%.

Most of the self-samplers left are 8H, 4HL and 4HH textures, which read only the top byte of each
word, kept in the top byte of a CT24 frame or a Z24 buffer, which drawing never writes: FFX keeps
small textures there. Those aren't counted as sampling their targets any more, though they still
end the batch before them, as reading pages drawn in it.

What holds the campfire now is the graphics domain. Not VU1's interpreter: letting compiled
blocks run through DIV, the EFU and the flag tests, calling the interpreter's timed version of
each, with a check at each pair for Q or P landing, took Katamari from 175% to 183% but left the
campfire as it was. It's the traffic: VIF1, the GIF and the GS pass about 16 million messages a
second there, one a quadword, which is what coarse scheduling would batch.

### Where the graphics domain's time really went

*Observed.* Counting rather than guessing: at FFX's campfire, each guest second, VU1 runs 103
million pairs, VIF1 takes 39 million words, and the GIF moves 15.5 million quadwords as 18 million
GS writes. Timing each scheduler event showed VU1, VIF1 and the GIF together took only about 60%
of the graphics thread. A third went to the clock taking in arrivals: `take_arrivals()` erased
the delivered messages from the front of the pending queue on every step, and with VIF1's inbox
full, thousands of DMA quadwords waited there, all moved each time. Compacting only once the
delivered half the queue took the campfire from 24% to 35% of real speed, and helped the GS and
the EE, which had the same queue.

Guesses from profiles kept pointing elsewhere: several costs that looked large (interpreted VU
pairs, a delivery segment per DMA quadword, the VIF's byte buffer) each turned out to be worth a
few percent. Events timed with the cycle counter, and counts of what each part does, found it.

Smaller pieces, each a few percent: VU1's JIT now compiles MAX, MINI, FTOI, ITOF, CLIP, MOVE,
MR32, MTIR, MFIR, MFP, ILW and ISW, and lets a block carry a burst past its end; VIF1 unpacks a
quadword at a time, with a loop of its own for plain unpacks; and a stream item waiting for room
goes in when the reader takes something, in a domain without processes, rather than trying every
8 cycles, which had split the graphics domain's runs 15 million times a second.

And FFX's mipmapped textures with MXL 1 but a NEAREST minifying filter, whose MIPTBP1 is zero,
looked as if level 1 lay on the frame. The GS reads past level 0 only with a mipmapping filter,
MMIN 2 to 5, so those aren't counted: 91,000 fewer VRAM snapshots a second, 35% to 40%.

The EE's reads of the graphics domain were costly for another reason: FFX polls VPU_STAT's VU1
bit 2.8 million times a second, and each read looked at the host's clock twice, for the
statistics, which cost more than the rest of the read. Only reads that wait are timed now, which
took the EE's thread from 5.2 s to 4.6 s over three seconds of the campfire.

### Shadow of the Colossus waits for the GPU once a frame

*Observed.* SotC's opening runs at 17% of real speed with no thread busy: the EE 53%, the graphics
domain 65%, the GS 34%. The GS spends half its running time waiting for the drawing thread, about
once a frame, 16 ms each: at the first line that shows the buffer just drawn, `begin_line()`
waits for every draw so far before composing it. SotC unmasks a GS interrupt, so the GS isn't
quiet, and the EE is held behind it, and the graphics domain then waits for the EE. A longer
lookahead hardly helps (17.3%). Skipping the wait, as an experiment with wrong pictures, gave
20.6%, with the graphics domain then the limit, as in FFX.

*Decision.* The display is composed without the GS waiting. A line that shows draws still to land
goes to the drawing side as a task, run in turn with the draws after bringing the pages it shows
up to date, and so does every line after it, and the picture count at the blank, until the GS
next finishes drawing, so that only one side writes the picture at a time. What's on screen isn't
something the guest can see, so nothing about the guest's timing changes, and the picture is the
same: the frames, the scenes and the snapshots are. Reading the picture between runs waits for
the queued lines. SotC went from 17% to 20.5%, and the scenes, which waited less often, from
219%, 203% and 296% to 239%, 209% and 328% on the GPU; on the CPU's drawing threads, from 146%,
88% and 255% to 203%, 168% and 281%.

### VU1's timing, held to a console

*Measured* with `scripts/vu-probe`, which runs small microprograms on the PS2 and in the emulator
and compares what they store. The latencies of Q and P, the flags' delay of four cycles, WAITQ
and the random number generator's taps all matched what the emulator did. WAITP didn't: it lets
go a cycle before P can be read. And data hazards stall, by rules a second suite measured: per
field, with a broadcast reading one field, the accumulator never waiting, and of the integer
unit only ILW's result waiting. Both engines stall by them now, and VU1's bursts last its own
cycles in guest time ([vu-hardware.md](hardware/vu-hardware.md#data-hazards)).

*A trap in measuring.* VPU_STAT doesn't show VU1 busy at once after CMSAR1 starts it, so a poll
that waits for VU1 to stop can find it stopped before it has begun, and read data memory while
it runs. The first results said EATAN and EEXP finished at 34 cycles, and the random numbers
went wrong after 22: those were reads of memory the program hadn't written yet.

### PRId, FCR0 and the registers no manual names, read on a PS2

*Measured* with `scripts/ee-probe`. PRId reads `0x2E20`, as the emulator had it, and FCR0 too,
where the emulator had a placeholder. The registers the BIOS writes that no manual names read
back as a scatter of values whose meaning is still unknown
([ee-hardware.md](hardware/ee-hardware.md#registers-no-manual-names)).

### Jak and Daxter, and how late INT0 reaches the core

*Observed.* Jak and Daxter: The Lost Frontier stopped after the PS2 logo. The SIF wasn't at
fault, whatever the IOP's state suggested: after its IOP reboot, commands and replies carried on,
the last a request to load `cdrom0:\IOP\989SND.IRX`, answered. The EE had stopped in a wait
for VBLANK start: it clears the request in I_STAT, enables interrupts, and polls I_STAT until the
request is back. VBLANK start was unmasked, so the kernel's handler took the request and cleared
it, at `0x8000040C`, before the poll could read it, every time.

*Measured* with `scripts/ee-probe`, running the same wait on a PS2: the poll sees the request in
64 of 64 fields, though the handler runs each time; the emulator saw it in 16. The interrupt
reaches the console's core 12 to 74 cycles after the request, and a program reads I_STAT before
then. INT0 now arrives 12 cycles late here, and INT1, measured the same way, 5; Jak reaches its
first screen, and Tekken Tag Tournament's demo its character select
([ee-hardware.md](hardware/ee-hardware.md#interrupts)).

*A trap in looking.* The shell's `grep` here skips files it decides are binary, and the
emulator's logs, which carry the consoles' output, can look binary to it: searches of them came
back empty, which looked like the emulator never touching the SIF's registers. `grep -a` reads
them as text.

### PATH3 stopped in the middle of an IMAGE packet holds the GIF

*Measured* with `scripts/gif-probe`: PATH3 gets an IMAGE tag for four quadwords and only two of
them, then VIF1's DIRECT gets a packet writing SIGNAL. VIF1's DMA ends, but SIGNAL doesn't reach
the GS, and GIF_STAT shows PATH3 still active (`0xE00`), until PATH3's other two quadwords come;
then SIGNAL does. GIF_MODE's IMT bit makes no difference to that, with fewer quadwords waiting than
one of its eight-quadword slices. The emulator's GIF already holds PATH3 this way.

*Observed.* Tekken 5's demo, still black after the PS2 logo, isn't stuck in the loop it was
sampled in: the flags that loop waits for read zero, so it's a wait each frame. Its PATH3 does
carry 320-quadword images, so the film's frames are being made; why they don't show is the next
question.

*Then, measured.* At 40 s it shows circuit 2 only, a 24-bit buffer at page 0x118, which each field
gets by copying a 32-bit 640x448 work buffer at page 0 in 64-pixel strips, twice, the second
blended at half alpha a line lower, to average the frame's lines into the field's. A second of its
GS writes, recorded and played on a PS2 with `scripts/gs-frame`, leaves VRAM as the emulator's to
all but 2 of a million words: the work buffer black on the console too. So the GS draws what it's
given, and it's given nothing: in that second there are no 640x448 uploads at all, only a 256x40
4-bit image and its palette each frame. The fault is before the GS, in the film's decoding or its
stream from the disc ([vif-hardware.md](hardware/vif-hardware.md#the-gif)).

### Tekken 5's film, behind a VIF that had lost its place

*Observed.* The DMA did read the film's upload chain, a CALL to a subroutine that for each of 40
columns sends A+D for TRXPOS, TRXREG and TRXDIR, an IMAGE tag and a REF to the column, yet the
GIF never saw one of those tags. Counting the stream from the EE's DMA to the GIF's PATH3 told
why: millions of items sent and only thousands delivered. The graphics domain's queue of
messages held 2.1 million, the oldest sent 5 seconds of guest time before, and growing: VIF1's
data, which the clock delivers in order with everything else, so the film's data waited behind
it. The EE's DMA had no way to see VIF1's FIFO fill, since a stream handed each item to the clock
as it was written, so the game ran on as if its transfers had ended, and VIF1 fell 0.75 s further
behind each second from 36.5 s.

*Decision.* A stream between domains now keeps each item in the writer's channel until the
reader takes it out, and the reader's domain says so with a message back. The writer fills the
channel as it would the reader's FIFO, only later, and can't be more than the channel's capacity
ahead (`MachineBuilder::connect`).

*Then.* With that, VIF1 stopped altogether at 35.5 s, its channel full, in an interrupt stall
on the code `0x8007FFE5`: a NOP carrying the interrupt bit, with a count and an immediate that
no packet would carry, so data read as a code. Its channel's chain shows why. The game's VIF1
chain has TTE set, so each DMA tag goes to VIF1 too, and one tag's upper half starts a V2-32
UNPACK of 9 vectors, 18 words, whose data runs 12 words in a REF, 2 in the next CNT tag's upper
half, and 4 in that tag's quadword. The emulator gave VIF1 the whole tag, the lower half zeroed, and the UNPACK took the
two zeros as data, ended two words early, and took the rest as codes. Elsewhere those zeros
were harmless NOPs.

*Measured* with `scripts/vif-probe`: a chain whose S-32 UNPACK of 16 words runs on through a
tag's upper half leaves VU1's memory with the 12 words before the tag, the tag's upper two, then
the first two words after it. So a VIF takes only a tag's upper half, in the middle of a command
too. The DMAC now marks the tags it gives a VIF, and the VIF skips their lower half; the
emulator then gives the probe's answer exactly
([vif-hardware.md](hardware/vif-hardware.md#tags-with-tte)).

*And the interlock it serves.* The game ends its VIF1 chain with a NOP carrying the interrupt
bit, so VIF1 stalls there, and its GIF chain with an IRQ tag after the film's frame; the channel
2 handler acknowledges D_STAT and clears VIF1's stall with FBRST.STC. VIF1 waits for PATH3 that
way each frame. Tekken 5's demo now shows Namco's logo at 34 s, its attract screen at 40 s, and
the opening film from 42 s. The system checks and the benchmark scenes keep their results.

*What holding writers back cost.* At first the scenes ran 5 to 17% slower. A message back for
every item taken added millions of messages, so the reader tells the writer in batches of an
eighth of the channel; that can't leave a writer waiting for ever, since a writer stuck with a
full channel and an empty reader would mean a whole channel's worth untold, past a batch. Telling
whenever the reader's FIFO emptied as well undid most of the saving, since a reader that keeps up
empties it all the time. The rest was the DMA's: Katamari Damacy's VIF1 fills the channel often,
and its channel looked again every 16 bus cycles, 7 million times in the scene, cutting the EE's
runs short. A channel whose peer is full now sleeps until room there wakes it, as one waiting on
an empty input already did, and the scenes are back within a few percent.

### Tekken Tag Tournament's noisy logo and grey portraits are what it was given

*Measured.* The demo's PS2 logo is horizontal streaks, and its character select shows grey
panels where the portraits go. Four frames of each, recorded and played on a PS2 with
`scripts/gs-frame`, leave the console's VRAM as the emulator's: the logo to the word, the
select screen but for the edges and filtered textures where `gs-probe` already finds the GS a
step or two off. So both are in what the GS is given.

*Observed: the logo.* The BIOS draws the PS2 logo from the disc's first 12 sectors, each byte
XORed with the first. (The drive was later found to do that XOR, with a byte of the disc's key, and
the emulator to have been leaving it undone; see "Every PS2 logo was grey outlines". The streaks
remain, now white on black.) Decoded that way and laid out in rows, Tekken 5's American logo makes the
picture at 384 bytes a row, and Tekken Tag Tournament's European one at 344. Laid out at 384,
the European logo gives exactly the streaks on the screen. The BIOS here is American, so it
reads every logo 384 wide, and a US console booting this disc, which only a modchip lets it do,
would show the same. That matches what's said of imported discs on such consoles. Rotating each
byte by three bits after the XOR, as some descriptions of the logo say, changes nothing visible
for either: the logos are nearly all 0x00 and 0xFF.

*Observed: the portraits.* The select screen's top panel is a single 8-bit texture, 640 wide,
drawn as two sprites, and no portrait is drawn over it. Left alone, it stays that way for 30
seconds, alternating INSERT COIN and CREDIT 0. A press of Cross at 58 s brings the portraits two
seconds later, and the selection works; one at 52 s, while the screen is still coming in, does
nothing. So the grey panel is the screen waiting for a player, not a fault. `scripts/games.toml`
now presses Cross there. Whether the console shows the same before a press can't be checked
here: the console is American and won't boot the disc.

*Corrected, 2026-11-12.* The grey panel was a fault after all, upstream of the GS, where the
recorded frames couldn't show it. The game chains data into the scratchpad with TTE, and a PS2
writes each tag there ahead of its data, which the emulator didn't. With that measured and fixed
(see "SPR-to with TTE writes the whole tag into the scratchpad"), the screen at 50 s shows the
portraits, a character and the timer without any press.

### Dithering's and depth ramps' large differences were a way of counting

*Observed.* `gs-probe` gave dithering a worst difference of 225 and depth ramps one of 255,
which looked like rules wrong, not rounding. Both came from comparing the words read back a
byte at a time. A 16-bit frame packs two pixels to a word in 5-bit channels, and a Z buffer's
word is one number, so a step of one in a low bit shows as a large difference in a byte when it
borrows across. Decoded in their own formats, every one of dithering's 609 differing pixels is
off by one in a single 5-bit channel, and every one of depth ramps' 3,776 differing words by
one. Flat dithering matches the console exactly, so the dither is right: these are Gouraud
colour's rounding, dithered, and Z's own. `gs-probe` now measures each suite in its format,
and the worst anywhere is two, in Gouraud colour and fog.

*Tried.* Fitting the 8-pixel blocks offline against the console's answers: a gradient through a
truncated reciprocal of the area, with K bits, stepped from block to block at F bits and within
a block at fewer, from the exact value or from a vertex, with any small bias, gets at best 75%
of the ramps' first rows, where the exact plane gets 87% of the ramps. Letting each unit ramp's
band have its own start offset, block step and step within a block, constant along the row,
fits only a few of the 32 bands. So the stepping isn't that simple: perhaps the step changes
along a row, or a block's start comes from the row above. The suites so far can't separate the
possibilities; a suite built for it, such as Z ramps shifted by sixteenths of a pixel, whose 32
bits show the stepper's fraction, would.

### Shallow ramps measured how the GS steps Gouraud colour

*Measured.* A ramp of 1/32 a step per pixel crosses a whole number only every 32 pixels, so where
it does shows the GS's error 32 times larger than a ramp of one a pixel would. 128 of them, each
starting 9/16 of a pixel further on, stepped only at the starts of blocks, every block flat, and
each block 1/1024 short per pixel of the exact step. From there, suites of shallow, vertical and
slanted ramps pinned down a rule that matches every ramp suite to within a handful of values in
ten thousand: blocks of 8 by 2 starting at a pair of rows' first pixel rounded down to even,
gradients through a reciprocal of the doubled area with 8 significant bits, stepped at 10 bits
between blocks and 4 inside them, from an anchor 2 pixels into each block, worked out from the
top vertex. [gs-hardware.md](hardware/gs-hardware.md) has it in full, and `scripts/gs-interpolation`
scores it, and the exact plane, against every suite the console answered
([gs-hardware.md](hardware/gs-hardware.md#gouraud-colour)).

*Surprise.* The blocks aren't at multiples of 8 on screen, as the first ramps suggested: those
all started near x = 16, where the two agree. And a falling ramp looked impossible to fit until
a bound in the fitting code, meant for values near zero, turned out to exclude values near 255.

*Left.* Triangles that vary both ways: the rule gets 83% of random ones, against the exact
plane's 81%, matching some triangles in every pixel and missing others by one throughout. Then Z
and fog, then putting it in the renderers.

*Then.* Gentle gradients both ways matched, so it's shape, not direction. Ramps whose left edge
slopes down to the left showed where blocks really start: every pair of rows shares one grid,
set by the top vertex, rounded one way when the middle vertex is right of the long edge and the
other when it's left. Each pair's own first pixel only agreed with that because the earlier
slanted ramps moved 8 pixels a pair. Those shapes' anchors are still off by a constant per
triangle that depends on the shape, which random triangles inherit: 85% of them now, and the
next measurement is of that offset against the left edge's slope and the middle vertex's place.

*Then.* Varying the gradient and the slope showed the offset was the distance from the top vertex
to the leftmost one times the gradient's 1/1024 shortfall, so the anchor comes from the leftmost
vertex; and the bent triangles' extra half step meant the GS works across a triangle from its
long edge. A triangle whose middle vertex is on the left comes out as its mirror image would,
pixel x as 1 - x. That took random triangles from 85% to 95%, and every ramp shape to 99.6% or
more.

*Decision.* The rule is now how both renderers shade Gouraud colour (`GsShading`), though 4% of
random triangles' values still differ, since that's far closer than the exact plane was: in
`gs-probe`, random Gouraud triangles differ from the console in 1,299 values, not 4,775, and
dithering in 113, not 604. The GPU and the CPU agree in every pixel, as before. The BIOS menu's,
the disc boots', the `basic` sample's and Disgaea's frames changed by a step here and there, and
were recorded again; the other scenes and samples draw no Gouraud colour that the rule changes.

*Then.* Fog steps by the same rule: the fog suite matches 94.1% of values that way against 91.6%
by the exact plane, so fog is shaded by `GsShading` too. Depth isn't: it uses a far more precise
reciprocal and pairs of pixels, and the best rule so far, 97.8% of random triangles against the
exact plane's 96.7%, isn't close enough to change the renderers for.

### Gran Turismo 4's pad, and its road behind a compiled macro instruction

*Observed.* Gran Turismo 4 ignored every button at its first memory card question. Its pad
library, in configuration mode, sends 0x40 once for each pressure button after 0x4F, and 0x4D to
map the motors, and the pad answered neither; the game retried its whole setup three times and
then left the pad alone. With the replies a DualShock 2 is documented to give (not yet measured
here: that needs a program on the IOP), it makes its game data and plays through its menus.

*Observed.* Its races then drew their scenery but no road, cars or mirror. A race frame's GS
writes, played on a PS2, drew the same, so the fault was before the GS; the interpreters drew the
road, and so did every JIT but the EE's (`PS2EMU_JIT`, new for this). Handing one kind of
instruction at a time back to the interpreter found it: the EE JIT ran COP2 macro arithmetic by
calling VU0's operation directly, skipping the wait for a microprogram that VCALLMS had started,
which the interpreter's path does first. So it read VU0's registers before the microprogram had
written them. A compiled macro instruction now takes the interpreter's path while VU0 is busy, and
the race draws whole. A test runs a macro instruction while a stand-in microprogram is pending
through both engines.

### Asking what games use, instead of playing them for faults

*Observed.* Every fault games turned up recently was a hardware behaviour that a probe of it
would have shown without the game, and most of the time went into getting somewhere in a game.
So the emulator now keeps a census of what a program asks of the hardware (`--usage`), and
`scripts/usage` compares the games' censuses with the probes': what games use that has never
been held to a PS2. Run over seven games' recipes, the IPU stood out: every game decodes films
through it, and nothing had compared it with a console.

### The IPU, held to a console

*Measured.* A new probe (`scripts/ipu-probe`) feeds the IPU bitstreams coded to order and
compares everything each command gives. VDEC matched at once, every code of every table. CSC
didn't: luma below 16 darkens rather than clamping, and products are cut toward zero. FDEC's skips
can fall 32 bits short, and BDEC's handling of what follows a macroblock had been a guess. The
stream has to end with a start code, or the last BDEC waits for one forever, which the first
version of the probe found by hanging ([ipu-hardware.md](hardware/ipu-hardware.md#what-isnt)).

### The EE JIT's emitter asserted on every plain memory operand

*Observed.* In a debug build, the EE JIT's random-program test aborted on an assertion that a
memory operand's index register isn't RSP. With no index, the operand carries RSP's number, as the
SIB byte encodes "none", so the assertion fired on every operand without one. The code it emitted
was right; the assertion now checks only a real index. Release builds, which have no assertions,
never noticed.

### Lines, and bilinear filtering past level 0

*Measured.* The census said every game draws through parts of the GS no probe had used. New
suites for them found most right: strips, fans and points, 24-bit frames and Z buffers, which
keep their top bytes, context 2, and REGION_CLAMP and REGION_REPEAT. Two weren't. Lines had been
guessed: ends rounded to whole pixels and stepped between. A PS2 takes the pixel nearest the line
at each position along its longer axis and decides the ends by diamonds, as Direct3D's rule does,
and shades lines by the same blocks and reciprocals as triangles, mirrored for lines drawn
leftward. And with REPEAT, bilinear filtering at a mip level past 0 wraps its second texel at
level 0's size, so the texel after a level's last is whatever lies beside it in VRAM: a texture's
small levels show their neighbours. Finding that took a second suite: the first placed levels a
page apart where level 0 needed two, and left the space around small levels unwritten, which a
console fills with leftovers from earlier suites. Each level now has an area of its own, its
surroundings marked. Both renderers now draw lines and mipmaps as measured, and work out the level
of detail's logarithm exactly, which matches a PS2's levels for 85% of pixels where 4 bits of
mantissa matched 75% ([gs-hardware.md](hardware/gs-hardware.md#lines)).

### What VIF1 writes to the fields a vector hasn't got

*Measured.* A new probe (`scripts/vif-unpack-probe`) sends VIF1 packets coded to order and reads
VU1's memory back. Every format, mask and mode was right, but the fields a V2 or V3 vector hasn't
got, which the manual leaves undefined and the emulator wrote as 0, aren't: they hold whatever
else is in the 64 bits the VIF has, so they come and go from vector to vector
([vif-hardware.md](hardware/vif-hardware.md#the-fields-a-vector-hasnt-got)).

### DMA chains, and a third CALL

*Measured.* Every kind of tag, sent to VIF1, matched but one: a CALL with the address stack full
stops the channel at the tag, its data unsent, where the emulator pushed a third address and
carried on ([vif-hardware.md](hardware/vif-hardware.md#chains)).

### The IPU's alternate scan, and samples past 10 bits

*Measured.* Rebuilding the probe's random blocks coefficient by coefficient found two rules. A
coefficient's weight is the matrix's for its place in the block, as the standard says: a test
stream's alternate-scan picture had been left unchecked in the belief that the IPU differed from
the standard there. And the inverse DCT wraps its result at 10 bits before holding it to
−256..255. The first random suites had also mixed in garbage: a macroblock starting with 8 zeros
makes the one before it look for a start code, so the generator now avoids it
([ipu-hardware.md](hardware/ipu-hardware.md#what-isnt)).

### A probe on the IOP, and the pad measured

*Measured.* The first probe on the IOP, a module loaded from `host:`. With port settings
recalled from memory the pad answered nothing; read back from the BIOS's PADMAN they worked, and
every config reply matched. What didn't: a pad answers only its reply's bytes, and SIO2 flags a
transfer that runs past them as it does a missing device
([iop-hardware.md](hardware/iop-hardware.md#the-pad)).

### Reading a memory card without disturbing it

*Measured.* Twice the console's card stopped answering altogether: a transfer a byte short of
the reply leaves a card deaf until it's reinserted, and a card reinserted answers only MagicGate
until MCMAN authenticates it ([iop-hardware.md](hardware/iop-hardware.md#the-memory-card)).

### A drive that wouldn't read, and how fast a real one does

*Measured.* The console's drive spun and knew the disc but never said it was ready, and
`sceCdInit` hung the console waiting. It wanted boot certification, which the browser sends at
power-on and ps2link's boot skips. Then the reads showed streaming on 16-sector ECC blocks four
times faster than one sector off them, which made the first runs, started ten sectors into a
block, look slow for no reason
([iop-hardware.md](hardware/iop-hardware.md#boot-certification),
[reads](hardware/iop-hardware.md#reading-the-disc)).

### A drive's window, and the emulator's first disc timing

*Measured, and modelled.* The drive keeps a window of four ECC blocks, so CDVDMAN's 64-sector
reads, each as long as the window, all miss, and a game's large `sceCdRead` goes at 2.4 MB/s, not
8 to 13. Timed by this window, games load as late as on a console, and recipes timed against
instant reads stopped working
([iop-hardware.md](hardware/iop-hardware.md#how-the-emulator-times-a-dvds-reads)).

### The SPU2's voices, held to a console

*Measured, and fixed.* The IOP probe now drives the SPU2 from the IOP and watches a voice's
registers every sample. Under ps2link nothing ran until libsd's reset of the S/PDIF output
register. Then the envelope's rates all matched what the voices had taken from the PlayStation,
but much around them didn't: an exponential decrease rounds down; each phase waits a whole
period before stepping, so slow rates sit still; a release can dip below 0 for a sample; key on
and off wait for an even sample, and a voice fetches for six samples before it plays. And NAX,
which games poll to follow a stream, is where the voice fetches next, four halfwords ahead of
what it plays, with a block's flags taken then; a voice never stops, and an end without repeat
mutes it and sends it on from the loop. The voices were rebuilt around a fetch pointer and a
queue of four halfwords, and the suite's 37 tests now match. With these, a voice that games had
released keeps running silently, as on a console
([spu2-hardware.md](hardware/spu2-hardware.md#voices)).

### What the SPU2 writes back, and the mixer it showed

*Measured, and fixed.* A census of the SPU2 over the games came first: they send nearly every
voice to the reverb, poll NAX and ENVX constantly, and never use noise or sweeps. Then the probe
learned to read sound RAM back through DMA, and found the SPU2 writing its signals there every
sample, as PCSX2 has it: voices 1 and 3, each core's mixes, and core 0's output. Through voice
1's ring the decoding could be compared sample for sample, and through the others the mixing.
The first decoding tests passed, but only because they read the ring after the sample had gone
from it, and both were empty; read in time, every sample differed. What's heard runs three
samples and a step ahead of the fetching that NAX shows, and the interpolation sums before it
shifts. With those, 966 of 971 samples match. The mixer had the output mix's voices and external
input swapped, muted a whole core where bit 14 only gates its voices, ignored a core's input
without AutoDMA, and rounded volumes toward zero
([spu2-hardware.md](hardware/spu2-hardware.md#mixing)).

### Reverb, held to a console

*Measured, and fixed.* The emulator's reverb came from the PlayStation's, and was nearly silent:
it shifted the effect volume as it does a voice's, so 0x7FFF was -2. Fed a burst through a
reverb set up path by path, a PS2 showed PCSX2's model to be close: each side at half rate on
alternate samples, through 39-tap filters, always running, with bit 7 gating only its writes.
But two samples late, until the filters took the current sample too and the right side went
first; and the crossed lines, which carry from one side to the other, came out early on one side
and late on the other until the cursor moved on between the two sides' steps. Now every path
matches within one. Along the way, reading sound RAM back twice cut the console off the network,
until the probe masked the DMA channel's interrupt it never handled
([spu2-hardware.md](hardware/spu2-hardware.md#reverb)).

### The GIF's packets, held to a console

*Measured.* The census said the GIF's handling of packets was the largest thing games use that
nothing had checked: every GS probe wrote its registers as A+D through PATH3, while games send
packed vertices and colours by the hundred million, through VU1's XGKICK as often as not. Sent as
games send them, through every path, all of it matched but one: PRE sets PRIM only in PACKED mode
([vif-hardware.md](hardware/vif-hardware.md#the-gif)).

### The depth test switched off, and a Z buffer behind a Z-format frame

*Measured, and fixed.* Next in the census came modes of the GS's that no suite drew with, among
them two that Final Fantasy X and Gran Turismo 4 use by the million: the depth test switched off
(ZTE 0), and frames in Z formats. With ZTE 0 a PS2 draws every pixel, whatever the test, but
writes no Z; the emulator wrote it. And with the frame in PSMZ24, a Z buffer in PSMZ32 isn't laid
out as PSMZ32 at all, but as PSMCT32: its Z for pixel (0, 0) lands where a colour buffer's would.
Transfers between the formats keep the usual renumbering of blocks, so it's the drawing that
lays the Z buffer out the other way from the frame. The first runs blamed both on Z's known
interpolation, until sprites, which have one Z, took that out. Gran Turismo 4's race now draws a
little differently. AA1, also in the census, differs along every edge, and stays open
([gs-hardware.md](hardware/gs-hardware.md#other-modes)).

### What playing the SPU2 as a console does costs

*Observed.* With the SPU2's voices never stopping, all 48 decode every sample, and each core's
reverb runs its 39-tap filters every sample whether it's on or not. The benchmark scenes' last
frames didn't change, but they run 7% to 8% slower (Katamari Damacy 258% to 230% of real speed,
Disgaea 196% to 180%, Sonic 309% to 287%), and the IOP thread's share of the time rose from 13%
to 20%, and to 30% in Sonic. The IOP thread isn't the bottleneck yet; if it becomes one, a voice
whose envelope is at 0 could skip the decoding and interpolation it doesn't need, but not the
fetching, which the end flags and IRQs follow.

### A MARK with the interrupt bit doesn't stall VIF1

*Measured.* Every VIFcode with its interrupt bit set stalls VIF1 once it's done, except a MARK,
which only raises the interrupt and carries on
([vif-hardware.md](hardware/vif-hardware.md#the-interrupt-bit)).

### A DVD sector's header holds a real IED and EDC

*Measured.* Read as a game reads them, a DVD's sectors carry ECMA-267's ID, IED and EDC, where
PCSX2's layout, which the emulator had, leaves zeros. The BIOS's CDVDMAN can't make these reads,
so the probe drives the drive itself, behind CDVDMAN's back
([iop-hardware.md](hardware/iop-hardware.md#reading-as-a-game-does)).

### A DVD's table of contents ends with an EDC

*Measured.* PCSX2's layout but for its last four bytes, an EDC
([iop-hardware.md](hardware/iop-hardware.md#the-table-of-contents-and-the-drives-other-commands)).

### The SPU2 reads a halfword a sample after NAX points at it

*Measured.* The IRQ address shows when a voice really reads sound RAM: a sample after NAX moves
to a halfword, with a block's header read along with its first halfword. A data port write
raises the IRQ at the address after it too, a DMA read only where it reads, and the reverb only
as it writes, never as it reads (`scripts/iop-probe --only irq`). Under ps2link the IOP has the
SPU2's interrupt enabled with nothing to answer it, which may be what twice cut the console off
the network: the probes now mask it ([spu2-hardware.md](hardware/spu2-hardware.md#the-irq)).

### AutoDMA takes a block per half played, and leaves what it played

*Measured.* With AutoDMA, a core takes a block each time it finishes half its buffer, into the
half just played, and none up front; it plays from the same free-running position as without
AutoDMA, and doesn't clear what it played. The emulator had taken two blocks at once, reset the
position, and zeroed each sample played (`scripts/iop-probe --only autodma`,
[spu2-hardware.md](hardware/spu2-hardware.md#autodma)).

### SPR-to with TTE writes the whole tag into the scratchpad

*Measured.* Chained into the scratchpad with TTE, each tag's whole quadword lands there ahead of
its data, where a VIF is given only the tag's upper half and the GIF nothing. With the tags there,
Tekken Tag Tournament's character select screen draws its portraits, characters and timer, where
it had drawn empty grey panels ([vif-hardware.md](hardware/vif-hardware.md#tags-with-tte)).

### A DMA channel resumed keeps what its last tag said

*Measured.* Stopped partway through a CNT's data and started again with CHCR's TAG written as 0,
a channel goes on to the chain's next tag; the emulator had read the 0 as REFE and ended the
chain ([vif-hardware.md](hardware/vif-hardware.md#chains)).

### A checkpoint holds the game as the emulator left it

*Observed.* After the SPR-to fix, the census's last stretch of Tekken Tag Tournament, from the
checkpoint at 62 s, sent the GS random register values, among them an image transfer 0 pixels
wide, which crashed the GPU path with a division by zero. The checkpoint had been made before
the fix, so the game's own state in it came from the old behaviour. Made again with the fix, the
same stretch plays through the character select into the first fight, further than the game had
ever got. The GPU path now lays a transfer 0 wide one pixel to a row, as the software path
does, and the GS warns of any transfer with an empty area; what a PS2 does with one isn't
measured.

### VIF0 stops at VIF1's codes

*Measured.* VIF0 has no OFFSET, BASE, MSKPATH3, FLUSH, FLUSHA, DIRECT or DIRECTHL: any of them
stalls it with ER1, where the emulator had run them
([vif-hardware.md](hardware/vif-hardware.md#vif0)).

### Texture format 0x09 is PSMCT24

*Measured.* Final Fantasy X samples textures in format 0x09, which the manual doesn't list. A PS2
samples it exactly as PSMCT24; the emulator drew nothing
([gs-hardware.md](hardware/gs-hardware.md#z-formats-as-textures-and-formats-that-arent)).

### VIF filling looks ahead

*Measured earlier, now modelled.* A vector the VIF fills while WL is more than CL isn't the row
but the data at the next vector's start, looked ahead to and not taken; modelled, the fill suite
went from 4 of 52 tests matching to 50 ([vif-hardware.md](hardware/vif-hardware.md#filling)).

### The EE waits for a scratchpad transfer before reaching the DMAC

*Measured.* Final Fantasy X's films came out with a third of each picture's macroblocks black,
deterministically, in every engine and renderer. Recording what reached the GS showed the black
was in the macroblocks it was sent, so upstream of it; making DMA bursts huge cured it, and
making only the transfer into the scratchpad deliver at once did too. A trace showed why: the
game starts a transfer of 96 quadwords into the scratchpad, then writes D_SQWC and D_CTRL, then
writes channel 9's MADR, SADR and QWC for a second transfer, without waiting for the first. In
the emulator that rewrote the first while it ran.

On a PS2 it can't (`scripts/ee-probe`): the scratchpad's channels hold the bus for a whole
transfer, and the EE's access to a DMAC register waits until it's done. A read of QWC just after
starting a transfer of 1,000 quadwords returns 0, some 2,500 cycles later, at about 2.5 cycles a
quadword either way; and the same two transfers set up back to back, as the game does, both land
whole. (The R5900's loads don't wait for their result until it's used, which hid this at first.)
The emulator now finishes a running scratchpad transfer before any access to a DMAC register,
and the films play cleanly. How long the EE waits isn't charged to it yet
([vif-hardware.md](hardware/vif-hardware.md#the-scratchpads-channels)).

### The JIT took the timer interrupt an instruction late

*Observed.* The interpreter takes the timer interrupt before the instruction on whose cycle
Count reaches Compare. The JIT ran a block through when Count reached Compare on its last
instruction, a delay slot more often than not, and took the interrupt after it. Its test of the
timer interrupt had never run its program: it set Status, which clears ERL, so in kernel mode
the program's address went through the TLB and every fetch missed. Running from kseg0, with a
handler at the R5900's interrupt vector, 0x80000200, it fails at every such point, and now passes
at every Compare from 1 to 180. No game's frames changed.

### Drawing fell behind without anyone seeing

*Observed.* The GS hands drawing to its own thread, or the GPU's, without waiting, and waited
only when the guest read VRAM back. In GT4's race drawing was five times slower than the rest
of the machine, so its queue grew by 200 MB a second and was drawn after the run ended, where
neither the benchmark's time, its drawing columns ("draw wait 0.0 s") nor the frame hashes, drawn
before the frame is taken, could show it. Only a run's whole wall-clock time, against the time
reported, gave it away. Sending now waits while too much is in flight.

### Two threads that take turns, and system calls that unwound

*Observed.* In SotC's opening, with drawing bounded, the graphics thread waited on the others
half its time, which read as the graphics domain having time to spare. But the EE and the
graphics domain take turns: while the EE runs the game, the graphics domain has nothing to do,
and while the graphics domain works through what it was sent, the EE polls a DMA's status, held
behind it. Skipping the polling made no difference, and neither did finer clock steps; only
sorting each sample by what the others were doing at that instant (`scripts/profile-phases`)
showed which work holds the run back. About 40% of the EE's work while it ran alone was the C++
unwinder: the interpreter raised every guest exception as a C++ exception, and SotC makes
600,000 system calls a guest second (GetThreadId, WaitSema and SignalSema around each poll).
SYSCALL and BREAK, which always raise theirs, are now taken directly, and SotC runs 20% faster.

Found again, 2026-11-24, from the other end: the JIT's 116 million slow loads in SotC's opening
are that polling, all but 2 million from one instruction. The loop calls a function at 0x1C35E8
that reads D1_CHCR and D2_CHCR and returns whether either channel is running, which the poll-loop
finder doesn't recognise, as it closes through a JAL and a JR and tests with BNEZL. Skipping it
by hand took 114 million passes down to 7.5 million skips and the EE's busy time from 40 s to
30 s, and SotC ran no faster (34.0% against 34.1%): the graphics domain's waits on the EE are
while the EE runs the game, not while it polls. A clock trace of the benchmark scenes gives the
split: the graphics domain runs without the EE for 36% of SotC's run and 33% of Gran Turismo
4's, the EE without the graphics domain for 23% and 27%, and both for 39% and 36%.

### Finishing scratchpad transfers at once lapped the MFIFO's drain

*Observed.* A census found Tekken Tag Tournament's fighters gone from its first fight, the stage
and the crowd drawn without them. Bisected from boot, it came with "the EE waits for a
scratchpad transfer before reaching the DMAC", above. Tekken Tag runs the channel from the
scratchpad as the MFIFO's source, filling a ring that VIF1's and the GIF's channels drain, and
finished at once on the EE's next DMAC access, a transfer larger than the ring's free space ran
over what VIF1 hadn't read yet. The emulator's source doesn't wait while the ring is full; at its
own pace it had stayed behind the drain. It's no longer finished early while it feeds the MFIFO,
which brings the fighters back; the channel into the scratchpad, which Final Fantasy X's films
needed, still is. What a PS2 does here, where the EE waits for a source that waits for a drain,
is a question for the console.

Asked, 2026-11-14 (`scripts/ee-probe`): with a ring of 256 quadwords and 32 to write, so that
the source never waits for room, a read of QWC 48 cycles after the start returned 0, about 100
cycles later. So the EE waits for the source feeding the MFIFO as for any scratchpad transfer,
and skipping it was wrong too. The source now waits while the ring is full, until the drain reads
some, which it never did before, and an access finishes it as far as there's room, one quadword
short of the drain's read position. The fighters stay. What the EE does while the source waits
for room is still unmeasured: probing it risks a source that never finishes and an EE that waits
for it forever, a hang ([vif-hardware.md](hardware/vif-hardware.md#the-scratchpads-channels)).

### A measured rule that never reached the renderers

*Observed.* Moving the software renderer to the GS's measured rules began with
`scripts/gs-probe --offline`, suite by suite. Two small sprite suites still differed from the
console, by exactly the 21 pixels the docs gave for the exact quotient, though the docs also gave
a rule that matched every pixel. The rule had been measured, and kept out of the renderers because
no one precision fitted large sprites too; but by its own numbers it fitted large ones better than
the exact quotient did. Both renderers now use it. Trying colour's block rule for U and V on
triangles first did far worse (5 pixels to 550), so texture coordinates there come through a
precise gradient, as depth's do.

### Depth, once its model was code

*Observed.* Depth's model had been worked out by hand, scored, written up and left, at 97.8% of
random triangles. Written as code (`scripts/gs-depth`), it could be asked where it missed: on
ramps of half a step a pixel, only the first odd pixel of every 4, always one high. Bounding each
pixel's step by what the console answered, rather than guessing at precisions, gave each step
exactly: one on the precise chain, one cut down to 4 bits, and steps back rounded up. Groups of 4
anchored at their third pixel then fit every pixel of 9 depth suites. Across all of Z32 it was
far worse at first, as the reciprocal colour uses is only good to a part in a million: 40 bits
([gs-hardware.md](hardware/gs-hardware.md#depth)).

### Z that folds under a 16-bit frame

*Observed.* Gran Turismo 4 draws a PSMCT16 frame over a PSMZ24 buffer, and the console wrote Z for
only half of each 32 by 32 square. Points whose Z named them showed the buffer is paged as the
frame is, holding half its Z: a pixel's Z goes where the usual layout keeps another pixel, x
taking bit 5 from y and y bit 4 from x, so rows 16 apart share a Z. A PSMCT16S frame doesn't
fold. Once the renderers folded Z, a probe failed only in full runs: the draw thread's bands of
8 rows raced on the shared words, as did the GPU's invocations. A PS2 takes the two rows in
order, so the draw thread now draws such a primitive whole, and the GPU draws its batch in tiles
32 rows tall, each invocation taking both rows. Drawing them on the CPU instead had cost Katamari
Damacy a third of its speed, because its batches fold too
([gs-hardware.md](hardware/gs-hardware.md#every-setting-games-use-held-to-the-console)).

### A tie in sorting the vertices

*Observed.* Triangles whose leftmost vertex is the bottom one seemed to go wrong only when their
values changed both across and down the screen, half a step low in half the bands and wandering
in the rest, and that looked like a puzzle in how the GS combines its two gradients. It was
simpler: that suite's two bottom vertices shared a row, where its matching twins' were half a
pixel apart. Sorted by height then x, the bottom-left one counted as the middle vertex, left of
the long edge, so the model mirrored the triangle; the console treats a flat bottom as having no
side. With one condition on mirroring, the suite went from 25,775 values off to 154, and random
triangles' remaining misses fell by a fifth.

### Levels of detail by the block

*Observed.* Where a mipmapped triangle changed level, the console's crossing fell past the exact
value by anything from none to a sixteenth and a half of a level, which looked like an imprecise
logarithm. Two bands crossing at the same Q, 9 pixels apart, differed by 3 pixels, and the bands
fell into two sets by whether they started on an even pixel. Every level change in four suites is
on an even column or row: the GS picks the level once per 2x2 block. Taking Q at the block's top
right pixel halved `q-ramps`' misses. Random triangles' remaining level misses didn't move, so
what they hold is something else ([gs-hardware.md](hardware/gs-hardware.md#mipmaps)).

### Antialiasing by distance

*Observed.* AA1 had been left unmodelled because the manual doesn't say how coverage is worked
out. Against the console's frame, an edge pixel's alpha was nothing like the share of the pixel
the triangle covers: pixels the triangle doesn't touch at all were drawn, with alphas up to 44 of
128. It is 128 plus 128 times the distance from the pixel's centre to the edge, measured along x
or y whichever crosses the edge more directly, to within 0.3 of a step: a fringe a pixel wide
outside every edge. Without blending that coverage is the blend; with blending it isn't used.
The one real frame with AA1, PS2SDK's cube, then still differed where faces meet, until the
fringe stopped writing Z ([gs-hardware.md](hardware/gs-hardware.md#antialiasing)).

### Count stood still while the EE was idle

*Observed.* Jak and Daxter: The Lost Frontier stayed on "Sony Computer Entertainment Presents"
for good. The EE was alive: it decoded, read the disc and fed the IOP sound, but idle two thirds of
the time. The screen is a Bink film, `MOVIES/LEG_ENG.BIK`, 270 frames at 29.97 per second, nine
seconds long, which the emulator took over a minute to play before its reads stopped altogether,
580 of its 688 KB in. The SPU2's auto DMA took sound at its right rate, 93.75 blocks of 2 KB a
second, and the game's own alarms on timer 2 fired when due. Bink's clock is neither: it reads
COP0 Count and divides by 294,912, the EE's cycles in a millisecond.

*The fault.* Count advanced only for cycles the engine ran. Idle loops and poll loops it skipped,
and the time the EE then waited for something to happen, went by without it, so with the EE idle
most of the time Count ran at a fraction of guest time, and so did the film. On a PS2 Count
advances every cycle, whatever the core is doing.

*Decision.* The EE keeps a count of the cycles Count and Random have advanced by, which software
can't write, and before each run brings them level with guest time; an idle EE also looks again
when Count reaches Compare, so the timer interrupt isn't slept through. Jak plays its legal
screens, title and opening film. The system checks keep their frames, so the BIOS and the test
discs never timed themselves by Count while idle.

### VIF0's DIR, and an UNPACK racing the program its MSCAL started

*Measured* with `vif-unpack-probe`'s `vif0-programs`, Katamari Damacy's VIF0 work: normal-mode
DMA with CHCR's DIR clear, UNPACK V3-32 and MSCAL. The console reads DIR back as 1, whatever was
written, and transfers as usual; the emulator kept the 0. It now reads 1 on channel 0, the only
channel of one direction measured.

Three rounds of UNPACK and MSCAL back to back: on the PS2 each program read its own round's
vectors, its loads in its first three pairs ahead of the next round's UNPACK. The emulator ran
VIF0 on through the next UNPACK first, since a VIF takes 32 words in a burst and its program
starts a cycle later. `vif-timing` swept it: the program waits 0 to 48 pairs before its loads,
on VIF0 and on VIF1. Whether the loads see the UNPACK behind isn't monotonic in the wait,
because the program's length moves the UNPACK within the DMA's transfer; the emulator follows
the same pattern at 29 of 34 waits, and misses at no wait (where the VIF must not run on) and
where its VU's 128-cycle burst runs ahead of the VIF. VIF0 and VIF1 differ at one wait, 21
pairs, perhaps their FIFOs' sizes. `vif-timing-2` and `-3` then held the packet still and
moved only time: a VIF takes a word a cycle, the DMA refills its FIFO 8 quadwords at a time 32
cycles after there's room, and a program starts 3 cycles after its MSCAL. VIF1 now works that way,
and catches VU1 up to each word before taking it while a program runs
([vif-hardware.md](hardware/vif-hardware.md)). VIF0 did too, until Katamari Damacy stopped on a
loading screen with VIF0 at the console's speed; it's left as it was, below.

*A probe setting.* The same suite's sums came out a unit in the last place apart until the
emulator ran with exact VU floats, as `vu-probe` always has; `vif-unpack-probe` now does too,
with `--fast-floats` for the host's
([vif-hardware.md](hardware/vif-hardware.md#how-fast-the-vifs-go-against-the-programs-they-start)).

### How long the EE waits for the IOP

*Measured* with `scripts/sif-probe`: round trips from the EE to the IOP and back, on the console
and the emulator. No lookahead between the CPUs fitted them: the SIF command took 2.3 times the
console's time at a lookahead of 8,192 cycles and was 17% quick at 512, while an RPC was 21% slow
and 28% quick. The long lookahead had only looked nearer for RPCs because its delay made up for
CPUs faster than the console's. Once the IOP's own timing was modelled, they came within 5%
([iop-hardware.md](hardware/iop-hardware.md#round-trips-from-the-ee)).

### The EE isn't one cycle an instruction

*Measured* with `scripts/ee-timing`: loops of one instruction timed with Count on the console.
Code that fits the instruction cache and pairs runs at two instructions a cycle, and everything
that waits costs several times to many times more: a data cache miss about 37 cycles, a register
read 10 to 84. Every unit measured until then had been timed against an EE that ran each at one
cycle ([ee-hardware.md](hardware/ee-hardware.md#how-long-its-work-takes)).

### The GIF's channel ignores TTE, and the PS2 logo waited on it

*Measured* with `scripts/gif-dma-probe`: packets of NOP registers sent to the GIF by DMA, normal
and chained, with TTE and without, then GIF_STAT and the GIF's tag registers read. After a chain
with TTE, GIF_STAT reads idle and GIF_TAG0 to 3 hold the last packet's tag, whatever the DMA tags'
upper halves say: the GIF's channel sends no tag. A packet whose data simply runs out does keep
PATH3 active (GIF_STAT 0x0E00), on the console as here.

The emulator had sent each tag's upper half to the GIF, as the VIFs take it. The BIOS's PS2 logo
chains its PATH3 packets with TTE and those halves zero, so every chain ended with a GIFtag of no
loops that doesn't end its packet. PATH3 stayed active, and every `sceGsSyncPath` in the logo
polled GIF_STAT through its whole timeout, 51 times. A disc's program loaded at 9.0 billion
cycles; it now loads at 3.0 billion, 20 seconds sooner. `gif-packet-probe`'s chains with TTE
drew the same either way, since an empty tag draws nothing, which is how this hid: only the
state the GIF was left in told them apart. Timing the EE's register reads as the console does
([ee-hardware.md](hardware/ee-hardware.md)) made each timeout 3.7 times longer, which is what showed
it ([vif-hardware.md](hardware/vif-hardware.md#tags-with-tte)).

### VPU_STAT says when VIF0 is working, and Katamari waits on it

*Measured* with `scripts/vpu-stat-probe`: transfers to VIF0 started as Katamari Damacy starts
them, with VPU_STAT, VIF0_STAT and D0_CHCR read as fast as the EE can. VPU_STAT's bit 7 is set
while VIF0 works through a transfer, and stays set after the channel stops until VIF0 has
finished. After an UNPACK and an MSCAL it hands over to bit 0, VU0 busy, with no moment of 0
between. (Measured again on 2026-11-20 with a finer loop, only the last of these holds up
without question; the rest is open ([vif-hardware.md](hardware/vif-hardware.md#open)).)

Katamari waits for VIF0's channel to stop, then for VPU_STAT & 0x83 to clear, then reads the
bitmasks VU0 left in VI1 to VI8 and follows pointers they select. The emulator had no bit 7, so
once VIF0 took words at its measured speed the wait ended with the MSCAL still in VIF0, and the
game read the masks of the round before. One selected a float, which it followed as a pointer
(0x4290E478); the TLB miss went to the kernel's DECI2 debugger, which waited forever for a host.
What had looked like the EE waiting for the IOP was that debugger polling SBUS. Untimed, VIF0
had always finished before the EE looked.

The same probe showed a 512-pair program started with VCALLMS busy for 515 cycles on the
console and 51 here. Two things made it short. The EE runs ahead of the other devices between
its accesses to them, and the bus brings them up to its time before each one; COP2 isn't the
bus, so VCALLMS started VU0 back where the devices were, and the EE's next register read ran
the whole program at once. Now VCALLMS, reads of VPU_STAT and writes of CMSAR1 and FBRST bring
the devices up first. And a program that ended partway through one of the VU's bursts read as
idle from the burst's start, up to 127 cycles early; it now reads as running until its last
pair's cycle. The program reads as busy for 502 cycles. On the console itself the same program
shows busy for 515 cycles after VCALLMS, 466 after an MSCAL alone and 342 after an UNPACK and
an MSCAL, which isn't explained. VIF0_STAT's FIFO count, and VEW, which the console doesn't
show while a program VIF0 started runs, still read differently
([vif-hardware.md](hardware/vif-hardware.md#the-registers)).

### Games' EE code runs up to twice as fast here as on the console

*Modelled* with a cost model held to every `ee-timing` test: six of eight benchmark scenes would
take 1.2 to 2.3 times the EE cycles the emulator charged, mostly in data cache misses; Sonic's
tight cached code came out slightly faster on the console, its pairs outweighing its misses
([history/ee-cost-model.md](history/ee-cost-model.md)).

### Compiled VU1 code ran past where its bursts ended

*Found* by Shadow of the Colossus's opening, which ended on different frames interpreted and
compiled, each repeatably and with any number of threads. Compiling only the EE or VU0 gave the
interpreter's frame, compiling VU1 the JIT's; hashing VU1 at the end of each of its 12.5 million
programs in both showed them apart from the first, yet a program replayed alone ran the same
both ways. The difference was the bursts. Before VIF1 writes VU1's memory, it runs the program
up to the write's time, and a burst runs no further than the next write due, so that loads see
memory as it was then. The interpreter stops at that time; a compiled block always ran its first
pass whole, past it, loading what the write was about to change, and moving where the next burst
started, which decides when XGKICK's packets go. Stopping only before loads and stores wasn't
enough: SotC still went its own way.

A block now stops before any pair once the burst's cycles are spent, as stepping does, before a
branch if the branch and its delay slot mightn't both fit, and even before its first pair, which
the core then steps. SotC's opening ends on the same frame both ways. It costs time where VIF1
feeds VU1 as it runs, since VU1's bursts are then a few cycles long: Katamari's first level went
from 64% to 52% of real speed, FFX's ruins from 76% to 64%, GT4's race from 51% to 40% and SotC's
opening from 34% to 20%; the rest are unchanged. Letting VU1 run long bursts again, exactly, needs
VIF1's writes to carry their times to VU1's loads ([rethinking-time.md](history/rethinking-time.md)).

Undone on 2026-11-18 for the JIT, which is the playable emulator's and may differ in time
([layers.md](layers.md)): compiled blocks run whole again, and SotC's opening may end a moment
apart compiled. The interpreter, the reference's, still stops where a burst ends.

### The EE doesn't wait for memory until it must

*Measured* with `scripts/ee-timing`'s mixed pairs, 2026-11-18. A miss, an uncached load or a
register read doesn't stop the EE: ALU work, hits, stores and branches go on past it, and only the
next access that needs the bus, or the first use of the value, waits. So the cost model, which
made every wait block, overstated what misses cost games
([ee-hardware.md](hardware/ee-hardware.md#how-long-its-work-takes)).

### Taken branches cost a cycle by where their delay slot falls

*Measured* with the same probe. A taken branch costs a cycle when its delay slot is in the next
doubleword, as fetch brings a doubleword a cycle, and only when issue keeps up with fetch. The
first loops measured happened to have their slots beside them, which made a loop's branch look
free ([ee-hardware.md](hardware/ee-hardware.md#how-long-its-work-takes)).

### A SYNC.P that never runs slows a loop

*Measured* with the same probe: the first loops each started just after a SYNC.P, which is
fetched with the loop's first instruction, in the same doubleword, and holds the pipeline 2 to 4
cycles a round though it's thrown away. Not modelled
([ee-hardware.md](hardware/ee-hardware.md#open)).

### The reference is exact only within a slice

*Surprise,* while measuring idle skipping in the reference (one domain, `--reference`): the DVD
boot loaded its program 56 cycles earlier with idle loops run than skipped, which looked like a
flaw in the skip. The scheduler's slice moved it further: 2,926,269,944 to 2,926,270,144 between
slices of 16 and 256 cycles, with the skip making 8 cycles' difference at either. Processes in a
domain take turns a slice at a time, so what one does reaches another up to a slice late; a
skipped loop wakes at an interrupt's own time, a running one when it next looks. Running the loop
is no truer than skipping it. [layers.md](layers.md) has the measurements.

### The PS2 logo lasts as long as the EE takes over it

*Measured* with `check-system`'s outcome checks, 2026-11-18. The untimed interpreter reaches every
milestone of the DVD boot within a few hundredths of a second of the reference until PS2LOGO
loads, then falls 0.7 s behind (207 million cycles) by its next restart, and stays there. With the
reference's EE timing (`--timed-ee`) and the four domains, it loads the disc's program 10 million
cycles from the reference; the JIT with its block costs, 20 million. So the logo's time on screen
is the EE's work on it, which one cycle an instruction overstates, and the domains change little.

### The CPU's drawing bands raced over textures

*Surprise,* timing the reference on Shadow of the Colossus, 2026-11-18: three runs from the same
checkpoint ended on three different frames, with the EE at the same PC, while one drawing band
(`PS2EMU_GS_THREADS=1`) gave the same frame each time. Each band draws every primitive's rows in
its part of the screen, so bands run ahead of one another within a segment. A segment ended when a
primitive read a texture drawn earlier in it, but not when one drew over a texture an earlier one
read: one band could draw the later primitive before another had sampled the texture for the
earlier one. Such a primitive now starts a new segment, and the runs agree, with each other and
with one band. `check-system --software-gs` hadn't seen it: its scenes don't draw over textures
in one batch.

### Presses at fixed times don't survive a change in disc speed

*Surprise,* holding games to the reference by outcomes (`scripts/outcomes`), 2026-11-18. Sonic's
recipe, with real disc reads, never reached the game's program in 44 s, in the reference or the
JIT: its presses are timed for `scripts/play`'s instant reads, and land elsewhere. With instant
reads, games reach the same milestones in the same order 3.3 to 4.2 s sooner. Games booted
without presses agree with the reference to a quarter of a second.

### An empty recipe left games out of the outcomes

*Surprise,* five games had silently dropped out of `scripts/outcomes`, 2026-11-19. Okami, Shadow of
the Colossus, Jak, Tekken 5 and Disgaea have `presses = []`, nothing to press, and the filter that
left out recipes still pressing at fixed times asked only whether `presses` was there, so since
recipes took steps every pass checked five games and said nothing of the rest. It now leaves out
only a recipe with presses in it, and all ten agree with the reference. Timing the pass showed it's
as long as its longest game, Katamari Damacy's reference at 25 minutes: six games at a time took
1731 s, ten 1763 s. Kept reference runs, used again while nothing they depended on changed, bring a
pass with nothing changed to 433 s.

### Where the reference's time goes

*Surprise,* profiling all eight benchmark scenes in the reference (`scripts/profile-capture`),
2026-11-19. Its machine thread is what limits it: the software GS's eight threads do most of the
CPU's work, but the machine waited on them for under 1% of its time, even in Shadow of the
Colossus. On that thread the EE interpreter is the most in seven scenes of eight, 25% (Katamari
Damacy) to 90% (Sonic), and VU1 the next where games use it: 24% to 33% of the thread goes to the
VU's own bookkeeping (stepping pairs, waiting for operands, the lower instructions) against 9% to
17% to its exact float arithmetic, which isn't where VU time goes. The scheduler, fibers and
events, the switching between parts of the machine, take 3% to 10%. Inside the EE, the issue
step is the most, a fifth of Sonic's thread, and a quarter of that is one lookup in the bus's page
table, to see whether code is cached: the table holds an entry for each 4 KB of the 4 GB space, 32
MB, so the lookup misses the host's caches; kept with the page of code instead, Sonic ran 3.5%
faster. A third of `step()`'s samples fell on its first and last lines, which looked like the cost
of calling it for each instruction, but inlining it made Sonic 9% slower: those samples were the
calls before them, landing late. And VU1's results loop went over all fifteen integer registers
for each pair to find the ones loaded; going over only those made Katamari 6% faster. All three
leave the reference's runs exactly as they were.

After those, the EE's loop has nothing left to find by profiling (2026-11-19, Sonic, release
build). The host runs it at 3.7 instructions a cycle, and mispredicted branches cost about 5% of
its time in all, so it doesn't stall; it simply does about two hundred host instructions for each
guest one, outside the instruction's own work, spread evenly: the timing model's issue and retire
nearly half, fetching and checking the decoded word, the interrupt check, counting cycles, and
`step()`'s own call. No piece is more than a few percent, so a 5-10% gain would need a different
shape, such as running a decoded block at a time with the checks done once a block, which isn't
a reference's simplicity.

### The reference's slice was only ever between the EE and the IOP

*Surprise,* 2026-11-20. The reference ran every unit in one domain, whose processes take turns
in slices of 64 cycles, so its results depended on the slice: the DVD boot loaded its program at
a different cycle for slices of 16, 64 and 256. But only two units are processes, the EE and the
IOP; everything else runs on events, which no process passes, or on items stamped with their
time. So the whole error was in what passes between the two CPUs. Giving the IOP a domain of its
own, kept by the playable emulator's clock on the same thread, with its messages to the EE a
fixed 512 cycles late, made the three slices agree exactly, and the reference faster: the DVD
boot at 57% of real speed against 37%, since the two CPUs now take turns every 128 cycles
rather than every 64. A latency of 64 cycles cost 2.4 times that. And no latency fits the
console's SIF round trips: they move in steps with it rather than smoothly, and the mailbox's
doesn't move at all, so the IOP's own speed, still a cycle an instruction, is what's off there.

### The IOP has a data cache, and a bigger instruction cache than thought

*Surprise,* 2026-11-20. The IOP is usually described as the PlayStation's CPU: a 4 KB instruction
cache, and a 1 KB scratchpad where the data cache would be. Timed on the console
(`scripts/iop-timing`, [iop-hardware.md](hardware/iop-hardware.md#the-cores-timing)), main memory
through KSEG0 behaves as if cached for loads, 1 KB in lines of 16 bytes, while the scratchpad
still answers at `0x1F800000`; and code of 8 KB runs from the instruction cache without missing.
The multiplier and divider are the PlayStation's: MFLO waits 6, 9 or 13 cycles by the size of
MULT's first operand, and 36 after DIV. A load from uncached memory takes 7 cycles, a register
read 5 to 38, and code too big for the cache about 2 an instruction. The emulator charged a
cycle for every one of them. Modelled, they brought the SIF's round trips from 15-30% short of
the console's to within 5%: what had looked like the SIF's latency was mostly the IOP's speed.

### Final Fantasy X's black screen was its credits

*Observed,* 2026-11-20. Left to play, Final Fantasy X's logos were said to give way to a black
screen from about 45 s, and it stood as the one known fault in a game for a day. Looked at again,
picture by picture to 90 s, it isn't one: the emblem fades out at 44 s, the opening's credits run
as small text on black from 46 s, and the ruins come up at 56 s, the credits going on over the
campfire. The reference shows the same, and so does the build that recorded the fault. A run
judged by how bright its pictures are, or stopped before the ruins, sees only black.
**Lesson:** look at the pictures, and run past the dark.

### A probe's own stores slowed what it watched

*Measured,* 2026-11-20. `vpu-stat-probe` polled VPU_STAT, VIF0_STAT and D0_CHCR and kept each change
in arrays in main memory. Each read took about ten cycles, yet the loop sampled only every 130 to
400 while VIF0's channel ran: every store missed the cache and waited behind the transfer it was
watching. Three findings about VPU_STAT's bit 7 came from those gaps and didn't survive a loop that
keeps its samples in the scratchpad, sampling every 34 to 48 cycles
([vif-hardware.md](hardware/vif-hardware.md#the-registers)). **Lesson:** a probe that watches DMA
keeps its own data off the bus, and times its own loop.

### Gran Turismo 4's films end in padding, and the IPU reads it as a PS2 does

*Measured,* 2026-11-21. Only Gran Turismo 4 met BDEC errors in the census: 162 between 120 and
135 s, in its menus' background films. Replaying a stretch of its own commands and stream on a
console showed every one of 9,488 commands leaving the stream where the emulator did, until a BDEC
GT4 runs past a picture's end, into padding: the console read 109 bits further before its error.
The padding gives a block more than 64 coefficients, which the emulator called an error and a PS2
doesn't; it reads on and drops them. With that, and IPU_CTRL's CBP clearing as each command
starts, GT4's errors fell to 9. A second replay then stuck the console's own IPU, busy for good
after one of them, where the emulator's rule for which errors stick didn't, so that rule is open
([ipu-hardware.md](hardware/ipu-hardware.md#open)). The replays used the game's data, kept out of
the repository and deleted after.

### Shadow of the Colossus spins through the kernel when it has nothing to do

*Observed,* 2026-11-21. Counting the JIT's calls out showed Shadow of the Colossus's opening
making about 80 million COP0 moves in its minute, and behind them 10 million system calls, where
other games make a few hundred thousand. Three calls, one place each: GetThreadId, WaitSema and
SignalSema, 3.1 million apiece, all from one loop. A low-priority thread of the game's spins
forever: each turn it tries to take from an object of its own, a lock and an unlock around a
check that finds nothing and returns at once, and every millionth turn it reads the real-time
clock. It's the game's idle loop, built of system calls, 55,000 turns a second.

It isn't a skip worth having yet. The idle and poll skips look for short loops on a register;
each turn here runs the BIOS's exception handler three times and changes kernel state that's
put back by the end of the turn, so a skip would have to show that a whole turn leaves memory as
it was, but for the counter. And the scene is held up by the graphics side, not the EE, so the
spinning costs host time the EE would only spend waiting. It's worth another look if the EE
becomes what limits this game. *(It did, a week on: with the graphics side's hold on the EE
taken away, the loop's cost was what set the pace, and the realtime machine now leaves such a
thread unrun: [realtime-mode.md](realtime-mode.md), "The EE's waiting made cheap".)* The game's code was disassembled from a memory dump, kept out of
the repository and deleted after.

### Tekken Tag's JIT dispatch was a loop waiting on a timer

*Observed,* 2026-11-21. Tekken Tag's fight is the benchmark scene the EE limits, and a tenth of
the EE's thread went on the JIT returning to its dispatch loop. Behind that, one instruction made
79 million of the scene's 80 million slow loads: a loop reading timer 0's COUNT until it reaches
2194, 1.7 million passes a second, each read charged a register's wait, which ends a compiled
block. Poll skipping left it alone, as a timer's count changes with time, not at events. But it
changes at known ticks (here every 512 EE cycles, at the bus clock over 256), so the loop is now
skipped to the next tick and runs a pass there: 3.9 million passes instead of 80 million. The
scene gained only 3%, as the GS's drawing, busy 97% of the time, has become what limits it.

### Tekken Tag's drawing waited on the frame it was drawing

*Observed,* 2026-11-24. The drawing that limited Tekken Tag's fight was mostly waiting: of the GPU
drawing thread's 44.6 s, 20 s went on bringing pages back from the GPU, 28,000 times, each
waiting for everything sent before it. The display asks for its pages before each line it shows
while drawing is pending, and the emulator counted DISPLAY's 512 lines as 512 rows of the
buffer. In interlaced FRAME mode both fields read the same row, so the circuits read 256: pages
140 to 219. The next frame is drawn just below, at pages 220 to 289, and every line after a draw
there waited for the GPU and read back 70 pages it never showed. Counting rows as the composer
reads them, MAGV included, left 1,900 readbacks: Tekken Tag went from 68% to 79% of real speed,
Gran Turismo 4 from 35% to 39%, with every picture the same.

### Tekken Tag's textures wrap round memory, but never read past their region

*Observed,* 2026-11-24. Tekken Tag's fighters are drawn from 8-bit textures at pages 497 and
494, declared 128 or 256 texels wide and 1,024 tall, which would run past the end of local
memory and wrap onto page 0, where the frame is drawn. Each triangle clamps its texels with
REGION_CLAMP to a region of the first rows, so it never reads that far, but the emulator worked
out a triangle's reads from the texture's declared size. It took 703,000 triangles in the
benchmark scene for sampling the frame they drew to, and drew each alone, after copying the
pages, with the GPU waiting on every one. Reads held to the region's rectangle, as a sprite's
already were, left 40,000, mostly the frame copied to the display, and took the scene from 90%
to 112% of real speed with every picture the same.

### Gran Turismo 4's runs varied with how the host ran the domains

*Observed,* 2026-11-25. Gran Turismo 4's census pictures changed from run to run on the same
commit, though its presses fell at the same guest times: from the car selection on, its frames
differed, by thousands of pixels with the software GS as with the Vulkan one, and with every JIT
off, but never on one thread. Cutting the clock's steps short at random points on one thread
reproduced it, which held the search to one question: what depends on where a run stops? Logs of
what each domain received, the EE's reads and writes of other domains, and every block the EE
ran found the EE one cycle apart from the other run where it ran a 30-instruction block whole in
one and cut in three in the other, at a stop that allowed no passing. The stop was an event VU0
had scheduled for its next burst, started by VCALLMS within the EE's previous run: an event
scheduled from inside a run lowers the running process's limit, but only a device access on the
bus told the EE's engine, which kept the budget it began with and ran past the event as far as
the run happened to go. The scheduler now tells the running process when its limit comes nearer
(`Process::limit_lowered()`), and the EE and the IOP take it into their engines' budgets, less
the cycles they haven't yet passed on. Threaded runs with the software GS are now the same, every
picture and the last frame; every benchmark frame and check is as it was.

That left the Vulkan GS's pictures differing by tens to hundreds of pixels, on one thread too.
Drawing a batch's tiles one workgroup at a time made them repeat, and finishing each batch before
the next didn't, so two tiles of one dispatch were touching the same memory. A batch was cut when
a primitive sampled pages drawn earlier in it, but not when one drew over pages an earlier one
sampled: the reflection on the car is drawn over a texture the same batch reads, and whether a
tile read it before or after another tile drew depended on the GPU. Cut there too, the Vulkan
GS's pictures repeat, and are the software GS's exactly, where at 150 s they had differed from
them by 6,452 pixels; the benchmark is as fast as before, every frame the same.

### Every PS2 logo was grey outlines

*Observed.* Every game's PS2 logo ended as a grey band with the letters in thin outline, instead of
white letters on black. PS2LOGO uploads the logo as a 384 by 64 texture, and the texture was the
disc's first 12 sectors byte for byte: 0x85 where the background goes and 0x7A in the letters on
Katamari Damacy, 0xC5 and 0x3A on Final Fantasy X. The pairs differ by 0xFF, and each disc's
background byte is the fifth byte of its key, which OSDSYS had read just before. So the logo is
stored XORed with that byte, and nothing was undoing it.

The drive does: PS2LOGO writes 0x1F40203A before it reads the logo, which the emulator warned
about and dropped. As PCSX2 has it, bit 0 there makes the drive XOR each byte it reads with the
key's fifth byte, and bit 1 rotate it. With the register kept, Katamari Damacy's, Final Fantasy
X's and Shadow of the Colossus's logos come out white on black, the blue light gathering into
them, and the last two are the same frame. Tekken Tag Tournament's European demo still shows
streaks, white now, for the width explained above. Every check and test is as it was.

The register goes in the saved state, so older states no longer load. Remade from boot through
the decoded logo, seven of the benchmark's scenes end on the frames they had. Gran Turismo 4's
race is the same place with the lap timer 0.63 s further on (17.750 for 17.116): its recipe now
reaches the checkpoint a little later in the race. The new frame is the same on one thread with
steps cut at random, and is the one recorded.

`check-system`'s `disc-logo` and `disc-logo-play` now guard it: the test disc built with
`make_test_disc.py --logo` carries a logo of plain shapes, stored XORed with its key byte, and the
frame while it's on screen is held to a recorded hash. With the register's write dropped again,
both fail.

### SWC1 and SQC2 never got a fast page

*Measured.* Final Fantasy X's film took the EE JIT's slow way for memory 49 million times in 20
seconds, 23 million of them SQC2 and 6 million SWC1, most to the scratchpad. A block's access
that misses its table of fast pages goes through the interpreter, then remembers the page for
the next, unless it's a device. `run_memory_access()` told stores from loads by a list that left
out SWC1 and SQC2, so their pages were remembered as pages to load from, and each store to them
missed again. Counted as stores, the film's slow SQC2s fell to 75,000 and its SWC1s to 39,000,
and the film runs at 101% of real speed where it ran at 98%. Nothing else changed: the slow way
gives the same result, only later in host time.

### A cycle lost in rounding split a block, and SotC's runs parted

*Found, 2026-11-26.* With the DMAC moving 64 quadwords an event rather than 16, SotC gave one frame
on one thread and another with its steps cut short. The determinism log (testing.md, "When two
runs differ") had the EE's exceptions agree until a SYSCALL came 35 cycles late, and its blocks
showed the first difference 56,000 cycles before: a block of 25 instructions, met by both runs
eight cycles before an event, run as 8 instructions in one and as 4, 1 and 1 in the other,
charged 30 cycles against 33. The run cut short had stopped between cycles: its limit, rounded
up, and its pass to the event, rounded down from the stop rather than from where it stood, came
to 7 cycles where the plain run had 8. The pass is now the cycles to the later limit less those
to the first, both counted from now. Bursts of 16 had never put a stop there; the fault was older
than them. The second time this day a sum of separately rounded times parted two runs that should
be one: a time worked out in two pieces is rounded once, from one point.

### SotC's stray polygons and grey sky were packets sent after they'd been written over

*Observed, 2026-11-26.* The census's pictures of Shadow of the Colossus's opening, before and
after XGKICK was paced as the console paces it (e121742; `screenshots/sotc/2026-11-25_11-13.png`
against `2026-11-26_12-28.png`): at 30, 40 and 50 seconds long diagonal polygons no longer cross
the frame, and the sky at 30 and 60 seconds has its clouds rather than a flat grey haze. SotC's
benchmark frame changed at that commit and at none of the day's others.

The emulator had sent a kicked packet 8 quadwords a VU1 burst, from data memory as it was then,
while the program went on. SotC's program at 0x0088 writes over its packet soon after kicking it
(found when the captures' replays disagreed, vu-programs.md), so what the GS got was partly the
next vertices and register writes: stray polygons, and fog and blending set from the wrong data.
A PS2 reads the packet a quadword every three cycles from the XGKICK (vu-hardware.md, "XGKICK's
pace"), ahead of the program's writes, which is what the probe measured and the emulator now
does. A timing measured for its own sake fixed what a game showed.

### PATH1 at the console's pace: the BIOS's packet that never ends, and a doubled event

*Measured and found by replay, 2026-11-25.* Once XGKICK's packet was read at the measured pace,
a quadword every three cycles (vu-hardware.md), the BIOS menu was black. Its first kick, at
0x12, is a tag of NLOOP 2 with EOP clear and then zeroes, which PATH1 takes as empty packets
until one ends, and that's in what the next program writes, about 200,000 cycles on. Sent all at
once as before, the zeroes cost nothing; read at the pace, PATH1 has to keep going while VU1 is
stopped, so it goes by VU1's cycles while the program runs and by time once it stops or waits.
Pacing by time throughout gave each engine different data: VU1's cycles and the scheduler's
time drift apart over stalls and whole-program runs, so a kick's due times even went backwards.

The replays also found VU1 scheduled twice: sending to the GIF during a run can make room, the
room's callback scheduled a run, and the run then scheduled another without cancelling it. Events
piled up until the scheduler's queue was most of the time. `VuCore::schedule()` now replaces a
pending run.

Two costs and a dependence came after. Waking a stopped VU1 for each quadword PATH1 read slowed
every VU1-heavy scene by 10 to 17%; waking it for 8, or at the packet's end, and sending what's
due straight to the GIF rather than through a queue, brought each back to within noise of
before. And SotC's frame changed from run to run, threaded, and with `--cut-steps` on one thread,
though not on one thread uncut, where the last commit's frame was the same either way. Logs of
VU1's kicks had the two runs agree, then the EE's next data arrive 41 cycles later, with VU1 idle
throughout: the wake for PATH1 was scheduled a tick after the quadword was due, off the EE's
cycles, and every event of VU1's after it fell between cycles, where where a step was cut
mattered. On the next whole cycle, the cut and uncut frames are the same. Every event of a
device's belongs on a cycle.

### Traces of EE blocks cost more than the links they replace

Joining the EE's compiled blocks into traces, with the link's checks made in line, was expected
to save the 8% of Tekken Tag's EE thread spent in the link routine. Following fixed targets (T1)
changed nothing, and following conditional branches as well (T2) made every scene 2% to 5% slower,
exact all the while. What a trace saves is a call, a return and an indirect jump that the host
predicts well, while it makes the same checks, and with a trace built at every block, each block's
code was copied into every trace that reached it. The link routine's 8% was mostly the checks,
which a trace keeps. Details in [jit-ir.md](jit-ir.md), "T2, measured and not taken".

### What three weeks without the sanitizers hid

The `asan` build was last run on 2026-11-03. Run again on 2026-11-27, with a thread sanitizer
preset beside it, the unit tests and the BIOS's boot showed five faults, none of which changed a
result in a release build, which is why nothing else had caught them:

- **The GS was torn down before its drawing thread.** Its members are destroyed in reverse, and
  the picture and most of its state come after the drawing side, so the thread was still running
  queued lines and draws against a GS half gone. The leak checker saw it as a picture composed
  into a destroyed frame. `~Gs()` now stops the drawing side first.
- **Two assertions failed in every debug build.** The reference keeps the GIF and the GS in the
  leading domain, and the machine still set the GIF-to-GS latency and the GS's quiet flag there,
  which the clock asserts are a follower's. Release builds compile assertions out, and what was
  written was never read. `MachineBuilder` now leaves both alone within a domain. It means the
  `debug` preset's tests had been failing unnoticed.
- **A null pointer to `memcpy`** in `Vif::unpack_bytes`, of no bytes, from an empty vector. The
  undefined-behaviour sanitizer printed it and the test passed all the same, so the preset now
  stops on it.
- **A follower's wait could be counted while the statistics were read.** A wait that ends as a
  run does adds to `waited_on` after `run_until` has returned, while `--stats` copies it. Both
  now hold a lock, the follower only when host time is being kept.

The thread sanitizer found no other race in the BIOS's boot on four threads, drawing on the GPU's
thread or the CPU's, with the same last picture from both. What it took to run at all is in
[testing.md](testing.md#everyday-checks).

### A compiled VU0 block read memory VIF0 hadn't written yet

*Measured* (`vif0-programs`, 2026-11-27). Of the seven suites that differed between the
reference and the playable emulator's fast paths, one was a fault. A compiled block runs whole,
past the end of its burst, which was decided for VU1 on 2026-11-18 as the playable emulator's
time ([layers.md](layers.md)). The same code ran VU0's blocks, where it changed work: an UNPACK
sent through VIF0 behind an MSCAL lands while the program runs, as Katamari Damacy sends them,
and a block of 24 pairs of NOPs and then loads ran to its end before the write that the console,
and the interpreter, land partway through it. The program summed the old vectors. A VU0 block now
runs only if it fits what's left of the burst, and is stepped otherwise: every benchmark frame is
the same and no scene is slower. The same rule for VU1 took Katamari from 125% of real speed to
3% and Final Fantasy X's ruins from 107% to 89%, so VU1 keeps its whole blocks.

The other six are suites of time, and differ because the playable emulator keeps its own:
`ee-timing`, `sif-latency` and `vpu-stat` give the same counts with its interpreters as with its
compilers, and the three `vif-timing` suites give the reference's counts with its interpreters
and differ compiled only on VIF1, by VU1's whole blocks (17 of 34, 140 of 210 and 116 of 336
match the console, where 3, 96 and 20 did before VU0's fix). `scripts/accuracy-status
--fast-paths` now holds suites of work to the reference and those six to their recorded counts,
and `scripts/check --full` runs it; it had failed on all seven since it was written, so it told
nothing.

### The IPU's inverse DCT is distributed arithmetic

*Measured* (the `idct-` suites, 2026-11-28). The IPU's samples had matched the exact transform in
98% to 99.9% of places, and three weeks of trying fixed-point transforms against the rest had got
nowhere. It came apart in a day once the questions were put to the console one at a time
([ipu-hardware.md](hardware/ipu-hardware.md#the-inverse-dct-and-samples-out-of-range)):

- The samples far out came a whole row at a time, in rows where a column's result passed 2048:
  the columns go first, and what they give is held in 16 bits.
- Blocks with coefficients in the top row only exercise the second pass alone. One input at a
  time, every weight was its cosine rounded to 14 bits, with no error at all, in 329,856 samples.
- Several inputs at once still missed by 1, rarely, and no rounding of the products explained
  it. Blocks chosen to sit a step from rounding the other way gave enough misses to see that
  only outputs 0 and 3 missed, and only with inputs 2 and 6 both there; and pinning that sum to
  its last bit showed input 6's weight as 4433 or 4434 by the *sign* of input 2.
- That's what a table read by the inputs' bits does. The circuit has no multiplier: it keeps
  the sum of the weights for each set of inputs, rounded after summing, and adds an entry for
  each bit of the inputs. A small negative number has all its high bits set, so beside it the
  other input meets the entry for both, 15137, where alone it meets 10703 and 4433.

With that the emulator gives the console's sample for every one of 4,949,568, where 7,294 of the
first 300,096 had differed, and every film's picture changes by a level here and there. What had
blocked the earlier searches was looking for the transform among those with multipliers, and
fitting whole macroblocks at once, where the two passes' errors couldn't be told apart.

### The EFU's reciprocal is DIV's, and DIV isn't truncated

*Measured* (2026-11-28). Looking for how the EFU rounds ERCPR, ESQRT and ERSQRT, the first thing
asked of the console was whether they're the divider's work at all. They are: ERCPR gives DIV's
1/x, ESQRT gives SQRT's root and ERSQRT RSQRT's, in 4,000 inputs each with no difference, and
their times are the divider's plus 5 cycles. So the EFU's rounding was never the EFU's, and the
emulator's own DIV, SQRT and RSQRT, which truncate as its sums and products rightly do, differ
from a PS2's in a half, a quarter and a half of random inputs, by one in the last place. Every
game divides.

What's known of the divider ([vu-hardware.md](hardware/vu-hardware.md#the-divider)): it gives the
quotient cut to 24 bits or one more, as a digit-by-digit division does that never corrects its
last digit, and for quotients a little over 1 the choice turns at sharp values of the divisor
that a threshold of −0.75 on twice the remainder explains, or one nearer −1 as the steps go on.
A radix-2 model with that threshold matches 93% of random quotients, and nothing tried matches
all. The emulator is unchanged: a rule that's right 93% of the time would move every game's
numbers once now and again when the real one is found.

The EE's FPU turned out to have the same divider, result for result, which made asking quick, and
dividing by 1.5 gave the clearest sight of it: the divider gives the nearer neighbour but for
one case in 270, and each of those has a quotient whose last 15 bits or more hold no two zeros
together. A radix-2 division kept in carry-save form does the same from the same length, makes
every exception a PS2 makes, and 2.6 times as many again. So the kind of divider is known and
one detail of it isn't.

### Gouraud's blocks start at the leftmost vertex

*Measured* (2026-11-28). The rule for Gouraud colour, blocks of 8 by 2 pixels stepped from an
anchor, matched every ramp suite and 96.6% of random triangles, and the misses had been taken for
something in how the anchor moves down a leaning edge. They were simpler. One failing triangle,
drawn again with its colours changing down the screen only, came out exact; changing across only,
a third of it was wrong, with the console's blocks 2 pixels left of the rule's. The rule started
its blocks at the top vertex's column, and the console starts them at the leftmost vertex's
([gs-hardware.md](hardware/gs-hardware.md#gouraud-colour)). No ramp suite could have shown it:
their left edges all move by a multiple of 8 pixels between the two vertices, which is the
blocks' own width, so both give the same blocks. Random triangles match 99.93% now, and 13 suites
gained, some from a thousand values wrong to none.

It took an hour, where the earlier search had stopped at "some shape the suites don't have yet",
by asking the console about one triangle with one thing varying.

### AA1 never stopped blending, and a random ALPHA showed it

*Measured.* AA1 without ABE had been written as its own blend, (Cs − Cd)·coverage + Cd, which
fitted every pixel of the suite that measured it, because that suite left ALPHA at exactly that
formula. `game-primitives` sets ALPHA at random, and its antialiased triangles came back black,
or the frame beneath, or doubled: AA1 turns blending on with whatever ALPHA says, and puts the
coverage where the pixel's alpha would go. The same suite gave two more: with ABE as well, an
edge's pixel whose alpha is exactly 0x80 blends by its coverage instead, which is why opaque
textures' edges soften and nothing else's do; and PRIM's FIX bit holds a Gouraud line at its
first vertex's colour. The three took the suite from 2,182 pixels differing to 637, and took
the hard outlines off Tekken Tag's street signs
([gs-hardware.md](hardware/gs-hardware.md#antialiasing)).

**Lesson:** a rule measured with one register at its usual value is a rule for that value. The
suites built from what games set, at random, are where the rest of it shows.

### Fog was never wrong: fogged triangles are drawn in blocks of 4

*Measured.* Fog's suite missed 1,016 pixels by one step, half of which a fog value one away
would have fixed and half a colour one away, and no rule for fog explained it. Drawing the same
Gouraud triangles twice, with fog off and with fog held at 255 toward white, which changes no
whole colour, showed the console's colour itself moving in 5% of pixels: only in the second
half of each block of 8. A textured or fogged triangle steps its colour in blocks of 4 pixels,
half a plain one's, as the GS draws half as many of those pixels a cycle. `fog` went to 12
pixels and `texture-functions` to 2
([gs-hardware.md](hardware/gs-hardware.md#gouraud-colour)).

**Lesson:** when two things are measured together and neither can be made to fit, hold one of
them still. The suite that varied fog and colour at once had been unanswerable for two weeks,
and the pair that varied one each answered in a run.

### The GS's reciprocal is a tangent line from a table

*Measured.* Sprites' texture coordinates fitted a reciprocal truncated at 28 bits when the
sprites were small, and nothing when they were large. Bilinear filtering over a checker texture
gives U to a sixteenth of a texel at every pixel, so a sprite 500 pixels wide bounds its own
gradient to a few hundredths of its last place; sprites built to sit just above a whole gradient
then bracketed how far the reciprocal falls short, width by width. It came out as a parabola
repeating every 16 widths from 4096, zero in the middle of each: the error of a straight line
laid against 1/w at the centre of a bucket chosen by the width's top 9 bits. Both large sprite
suites went from 1,992 pixels differing to none, and the same reciprocal, taken of a triangle's
area, cleared most of what U and V still missed there. It also explains what depth's suites had
shown for two weeks without a rule: only areas of exactly 10 significant bits ever kept their
full gradient, because those are the centres
([gs-hardware.md](hardware/gs-hardware.md#texture-coordinates-on-sprites)).

**Lesson:** an error that fits no precision may not be a truncation at all. Bracketing it one
input at a time, and then sweeping that input, drew the function before anyone had to guess it.

### Depth's gradient is two products, from the lowest vertex

*Measured.* Once sprites had shown the reciprocal, depth's long-standing residue came apart in
an afternoon of single questions. A Z difference under 2^16 goes through that same tangent-line
reciprocal in one product. A larger one is split into 16-bit halves, each multiplied by a better
reciprocal, of 32 significant bits, and each cut on its own, so the step can come out one under
what a single cut would give. With a difference on each edge, the halves combine with the edges
first; and the differences are taken from the triangle's third vertex. That last was first
written down as "the vertex with the least Z", which the probes fitted exactly, all 346 of them,
because the kinds drawn happened to put the least Z there. Keeping the probes as suites with
their differences' signs and sizes drawn at random showed it within the hour. The table's
256 entries, each just under its reciprocal or not, had been asked for that morning. The three
suites built to chase the reciprocal went from 7,016 pixels differing to none, and the ramps
across all of Z32 from 1,938 to 142
([gs-hardware.md](hardware/gs-hardware.md#depth)).

**Lesson:** ramps over a power-of-two area, where the reciprocal is exact and the step whole,
took every unknown but one out of the picture, and each later probe changed one thing from
there. The kept suites, random by design, could score a rule but never suggest one; and a rule
from hand-picked kinds isn't measured until random ones have had a go at it.

### S, T and Q share an exponent, and the GS doesn't divide

*Measured.* Texture coordinates given as S, T and Q had been interpolated as planes of whole
floats and divided exactly, and missed a pixel here and there for no reason found. Two probes
took it apart. Long bilinear ramps of S alone gave its gradient, and with S values that were
any floats, that each is first cut to 15 bits. Then a frame of 16,384 four-pixel sprites, each
with one S and one Q, gave the quotient itself for thousands of pairs a run: a Q with a long
mantissa came back as if it had 12 bits beside a large S and 13 beside a smaller one, because S,
T and Q are all held at the largest one's exponent; and what's left is no division at all but
S times a reciprocal of Q read from a 128-entry table with a straight line between entries.
The entries were asked for one by one. The same day's Gran Turismo 4 frame moved in 64,000
pixels, by a step or two each
([gs-hardware.md](hardware/gs-hardware.md#s-t-and-q)).

**Lesson:** a grid of tiny primitives, each with constants of its own, turns one frame into
sixteen thousand answers about a function of two inputs. Ramps are for gradients; grids are
for arithmetic.

### The table behind 1/Q holds lines, and a wider texture read them

*Measured.* The first reading of the GS's reciprocal table took each entry to be one number and
the line to the next to be drawn between two of them, and left 154 of 16,000 pairs wrong with
one slope seen that wasn't its entries' difference. The pairs couldn't say more: over a 64-texel
texture a sixteenth of a texel is 32 units of the reciprocal. Over a texture 1,024 texels wide
it's 2 to 4, at any of Q's 15 bits, and four frames gave 128 places along each of the 128 lines.
Each line is a start and a fall of its own, in halves of the reciprocal's last place, and the
falls are the exact ones rounded; no line starts where the one before ends. Random pairs then
matched 32,768 of 32,768, and with the division exact the ramps of Q gave up the rest the same
afternoon: S, T and Q are held two bits finer between vertices than at them, the reciprocal
takes 16 bits of Q, and negative values are cut as two's complement cuts
([gs-hardware.md](hardware/gs-hardware.md#s-t-and-q)). Random triangles with S, T and Q, plain
or bilinear, with any signs, now match the console on every pixel.

**Lesson:** when a probe can't resolve a value, change what a step of the output is worth
before taking more samples. Sixteen times the texture's width did what sixteen times the samples
couldn't.

### A texture under 8 texels across doesn't wrap its filter

*Measured, by accident.* The wide texture's frames came back at half the red the emulator drew.
The texture was 2 rows tall and V sat between them, so bilinear filtering read row 1 and then
"row 2", which the emulator wrapped to row 0 and a PS2 didn't: with REPEAT, the second texel of
a pair is wrapped at 8 texels where the texture is smaller than that, so textures 1, 2 and 4
texels across blend their last texel with the one beside it in memory
([gs-hardware.md](hardware/gs-hardware.md#mipmaps)). Katamari Damacy's first level changed in
175 pixels with it. The same day it turned out to be the whole of an older finding, that
bilinear filtering "past level 0" reads past a level's edge: that had been written as the second
texel wrapping at level 0's size, from the small levels of a 64-texel texture, and a sprite at
the edges of levels 1 to 3 showed those wrap properly. It's levels under 8 texels, whichever
level they are.

**Lesson:** a probe's oddity that "doesn't matter for this measurement" is the hardware saying
something. The half red was decoded around for an hour before it was asked about.

### S / Q has an end, and a Q of zero goes there

*Measured.* The same sprites with S 32 times Q all came back one colour: a coordinate of 2,048
texels or more isn't wrapped into the texture, it's held at the last sixteenth below 2,048, and
bilinear filtering doesn't take its half texel off that. Minus 2,048 is the other end. A Q of
zero sends any S but zero to the end its sign says, minus zero to the other one, where the
emulator had divided by one ([gs-hardware.md](hardware/gs-hardware.md#s-t-and-q)).

### The level of detail is a table of 128 steps, taken once a block

*Measured.* The level of detail had been fitted, two weeks before, as K − log2|Q| · 2^L with the
logarithm cut to 8 bits, raised by 9/256 and taken at the top right of each 2x2 block: three
fudges that got ramps of Q to 696 pixels off and left "L of 3 lags more" and "some triangles
are off by whole levels" unexplained. Once S / Q was exact, a frame of sprites with one Q each,
blending two marked levels, showed the level of detail itself for every 15-bit Q: it changes
only at each 1/128 of the mantissa, by a fixed step off K that doesn't depend on K or on Q's
exponent. For L of 3 the 128 steps are the logarithm rounded to 7 bits; for L of 0 and 1 they
are tables of their own that no rounding of it gives. And ramps of Q across triangles, with the
same blend, showed every step of the level at one x in four: a triangle's level is worked out
once for each block of 4 pixels by 2 rows, the blocks colour steps in, at the block's second
pixel, or where the triangle doesn't draw that pixel, at the nearest one it does
([gs-hardware.md](hardware/gs-hardware.md#mipmaps)). The last part came from triangles built
so that the GS's plane for Q is exact and rises one table entry a pixel: each pixel's level
then names the pixel its Q came from, and the rule could be read off a printout. Ramps of Q
went from 696 pixels differing to none, and the random triangles over mipmaps from 777 to 22.

**Lesson:** each fudge in a fit is a mechanism not yet found. "Raised by 9/256" was a table's
rounding, and "the top right pixel of a 2x2 block" was half of a block of four. And a suite
with settings drawn at random found, on its first run, that the fitting frames had never used
the bilinear filters.

### Bilinear filtering rounds twice, and no test texture could see it

*Measured.* Bilinear filtering had been "confirmed on every pixel" since the first week of
probes: four texels, two 4-bit weights, one shift by 8. It was confirmed with a checker
texture, whose red varies across and green down, and with a texture of each texel's own
coordinates, the same. For a channel that varies one way only, filtering across and then down
with a cut between is the same number as one shift at the end. A PS2 cuts between: across
first, to a whole number, then down. With a texture of random colours the old rule was a step
too high in 10,808 of 16,384 sprites, so in most filtered pixels of every game
([gs-hardware.md](hardware/gs-hardware.md#bilinear-filtering)). What gave it away was 116
pixels of the mipmap suites, where a small level's texels blend with the marked ones beside
them and so differ both ways.

**Lesson:** a test pattern chosen to make one thing easy to read can make another impossible
to see. Each stage of a rule needs inputs that vary in every way that stage could care about,
and "every pixel of the suite matches" says only what the suite's texture could show.

### The reference ran on two threads, one of them spinning

*Observed.* [layers.md](layers.md) says the reference's two domains share a thread, and
`--one-thread` made no difference to it, which looked like proof. It was the opposite: nothing
had told the clock, a machine that isn't told gives each following domain a thread, and the
flag belongs to the playable machine. The IOP's domain sat on a thread of its own, spinning
while it waited for the EE, which is nearly always. Results never showed it, as they're the
same at any number of threads; a profile did, with a second thread as busy as the first. On
one thread a boot takes the same time, and eight at once, as the checks run them, 52 seconds
each where they took 60 ([speed.md](speed.md), "The reference, profiled").

**Lesson:** what's guaranteed not to change results can't be checked by results. A statement
about how the machine runs, as against what it computes, wants its own look: a profile, or a
count of threads.

### A scene's last frame said "ok" while a frame in its middle differed

*Observed.* A realtime run of a scene was scored by its last frame against the playable
machine's, since that had caught Gran Turismo 4's race starting 15 seconds early. Scored by a
frame each second, the same race with VIF1's UNPACKs done in bulk has its last frame exact
and one frame, 7 seconds in, with a different road below the horizon; no frame before or after
it differs. The frame was caught while the game was drawing it, and the licence moves when,
within a frame, the drawing lands. Nothing the game does changed
([realtime-mode.md](realtime-mode.md), "Divergence").

**Lesson:** one sample says whether two runs agree at that moment, and neither how they got
there nor what kind of difference it is. With many, the worst says that something moved, and
the mean says whether it lasted.

### The two heavy games wait for the graphics side in opposite ways

*Observed.* Both had been described as polling until VU1 is done. Counted, neither reads
VU1's status to speak of. Shadow of the Colossus sends a whole frame as one DMA transfer on
channel 1 and reads that channel's CHCR until it ends, 116,000 times a frame and 97 million in
20 seconds, then takes one FINISH from the GS; it does nothing else meanwhile, so its EE and
its graphics side never work at once, on a console either. Gran Turismo 4 polls nothing: its
list has VIF codes with the interrupt bit, 81 a frame, and at each VIF1 stalls until the EE's
handler has read VIF1's CODE, sent a transfer to the GIF and let it go, which is how the game
slips textures in between a list's parts. A bound taken just before, 78% and 92% of real speed
"with the wait answered early", had assumed something a rule could answer; what each game
waits for is the time the graphics side reaches a point, and only its work gives that
([realtime-mode.md](realtime-mode.md), "What comes back, counted").

**Lesson:** count what a wait is for before bounding its removal. "The game polls" described
two different programs, and the count took minutes.

### The events between VU1's programs weren't what they cost

*Observed.* Shadow of the Colossus runs 8.5 million VU1 programs in 20 seconds, and the
graphics side spends 3 microseconds on each, 1.2 of them outside VU1's code, unpacking and
the GIF's packets; the scheduler fired 4.6 events a program. A loop that runs a program at
its MSCAL and goes on to the next code in the same event took four fifths of those events
away, and the graphics side's time fell by a tenth, not the two fifths the profile's sorting
had promised. What had been sorted as machinery, VIF1's pump and codes, is work done for each
code and word whichever way it's reached ([granularity.md](granularity.md), C7, stage 4).

**Lesson:** a profile sorted into "kept" and "dropped" is a guess about which is which. The
cheapest test of the guess would have been the count that came after: events a program,
times what an event costs, which was 0.3 microseconds of the 1.2.

### What the EE does while it waits only hides while something longer runs beside it

*Observed.* VIF1 and VU1 run in spans of 16,384 cycles made Shadow of the Colossus a quarter
slower, where 1,024 made it 6% faster, with each thread doing the same work in both. While
its frame is drawn the game spins on a DMA channel's CHCR, 116,000 reads a frame, through a
function call and the kernel, and the EE's thread has 16 host seconds of that in 20 of the
guest's: six the reads, ten the kernel and the game's other threads. It had never shown,
because the graphics side's 24 seconds run beside it. A span as long as the lookahead does
its work at the time it starts, the EE is held a lookahead past that, and when the span is
done the EE must work on to its end before the graphics side may go on: the two take turns,
and the 16 seconds are added where they had been hidden. Skipping the reads by hand took six
seconds off the EE's thread and nothing off the run, as it had a fortnight before
([granularity.md](granularity.md), "Why a long span is slow").

**Lesson:** a cost that overlaps a larger one reads as free until the larger shrinks or the
overlap goes. Before making one side of a pair faster, find what the other side costs alone;
and a first account of it (here, "it's the spinning") wants its own test before it's
written down as the reason.

### Overlap gave nothing, because the EE's idle is as dear as its work

*Observed.* A crude overlap of Shadow of the Colossus's EE and graphics side ran the game
exactly as before, frame for frame, with the EE no longer held by the graphics side at all,
and took the same 33 seconds. The model behind it had the EE "working for 16 seconds beside
the list". Ten of those are the game's idle thread, a loop of three system calls found a week
before and left, as the graphics side was the limit. Freed from the graphics side, the EE
still crosses a field of guest time in 12 host milliseconds of that loop, and the graphics
side, which may not pass the EE, is held to its pace while it has a list to draw. And the
list's true end, in the frames that take two fields, is past the vblank: the EE was only ever
seeing the DMAC finish feeding it, a third of VIF1's time before the end
([overlap.md](overlap.md), "Step 3, bounded").

**Lesson:** a domain that others may not pass sets their pace by how fast it crosses guest
time, whatever it's doing there. "The EE has nothing to do" and "the EE costs nothing" are
different claims, and the second was never measured.

### An interrupt nobody raises held the EE for a quarter of a run

*Observed.* The GS tells the clock it can't interrupt the EE when every source is masked, and
then the EE needn't wait for it. Gran Turismo 4 and Shadow of the Colossus both leave FINISH
unmasked. Gran Turismo 4 never raises it in a race. So the EE, which may not pass a domain
that might interrupt it, waited 5.7 seconds in 20 for the GS to work through register writes
that couldn't. FINISH and SIGNAL are raised only by a write to those two registers, which the
GIF sees on its way; with the GS saying so, and the GIF saying when the last went, the GS
holds the EE back no more than the graphics side does, and Gran Turismo 4 runs 7% faster with
every frame the same ([speed.md](speed.md), "The EE held by a GS that had nothing to say").

**Lesson:** "it might" isn't one promise. What a domain might send, and what would have to
happen first, is known more finely than whether a mask bit is set; and the count of how often
the EE was held behind each domain had been printed in every run's statistics for weeks.

### A trace that started on one clock and ended on another

*Observed.* `scripts/profile-phases` found Shadow of the Colossus's EE held 2% of the time
where the run's own statistics said 43%, and for a day the tool was set aside for that scene.
Nine in ten of the trace's events had a negative length. When the clock was given a cheap
reading of the host's time, from the processor's cycle counter at a rate measured over a
millisecond, the start of each wait came from it, and the end, written by the trace, still
came from the steady clock. The two part by up to a thousandth: milliseconds in a few
seconds, against waits of microseconds. The tool, looking for the wait a sample fell in,
passed over every one that ended before it began. Gran Turismo 4's figures had come out
near right, the drift going the other way in that run. A trace now reads the steady clock
at both ends ([speed.md](speed.md), "Looking again").

**Lesson:** a tool that disagrees with a count is a bug to find, not a tool to set aside;
the sum of its own events against the run's length would have shown it in a minute. And two
readings of "the same" time are two clocks unless they come from one call.

### Katamari Damacy's EE works half as hard again without VU0's sticky flags

*Observed.* A licence that makes a VU program's flags only where a flag test can read them
left every frame of eight scenes as it was. Applied to VU0's programs as well as VU1's, it
left Katamari Damacy's frames as they were too, and its EE ran 117 million instructions in 20
seconds where it had run 72 million, skipping 0.67 million idle loops for 1.12 million. The
only thing given up was the status's sticky bits. The EE reads VU0's status after a program
(CFC2), and with those bits missing the game takes a longer way round to the same picture.
The licence is VU1's alone ([realtime-mode.md](realtime-mode.md), "VU1's flags only where a
test reads them").

**Lesson:** the same frame isn't the same run. The stage table showed it, the frame hash
couldn't; a licence is checked against each scene's stages as well as its pictures.

### Gran Turismo 4's list waits a lookahead at each of 81 stops a field

*Observed.* In a race, VIF1's list has 81 FLUSH codes a field with the interrupt bit. VIF1
stalls at each until the EE's handler cancels the stall, which is all the handler does nine
times in ten: read VIF1_STAT, read the code, write FBRST. The interrupt crosses to the EE as
any message does, a lookahead after it's sent, so each stall lasts 16,597 cycles in the
realtime machine, 16,384 of them the lookahead; and two stops in three come two cycles of
VIF1's work after the last. VIF1 stands stalled for 27.7% of guest time. A console's handler
answers in a couple of hundred cycles ([overlap.md](overlap.md), "Gran Turismo 4").

Shortening the stalls made the run no faster, and slower where the EE was held closer to do
it: the race shows the same frame whatever their length, and the EE's work alone only moves
to the field's end ([overlap.md](overlap.md), "A shorter stall").

**Lesson:** a latency chosen for speed is also a time the guest waits wherever one side
stops for the other, and a game can stop for it thousands of times a second. But where a
side's idle time sits in a frame isn't what the frame costs: that's each side's work, less
what of it falls in the same guest time. The stalls
were in every profile as the EE "working alone"; counting them by the guest's clock is what
showed them. And a second, about the work that day: for an hour the experiment's builds
failed and its runs used the binary before, because the build's output was searched for a
word the compiler doesn't print that way. A build is checked by its last line.

### Gran Turismo 4 draws on the pages its palettes live on

*Observed.* In a race, Gran Turismo 4 loads the CLUT 967 times a field, and nearly every load
reads pages the GPU has drawn: the game sets the frame buffer to an address in texture
memory, in a Z format 640 wide, and draws sprites there each frame, on the same pages as its
palettes. Two pages take 700,000 of 1.15 million loads in 20 seconds. Whether the sprites
touch the palettes themselves isn't known; they touch their pages, which is all the drawing
side keeps. So each load is a dispatch on the GPU, two fifths of the drawing thread's time
([speed.md](speed.md), "The stages again").

**Lesson:** the thread that draws is mostly off the CPU, waiting for the GPU, and a profile
of the CPU shows a twelfth of it. Timed by the wall clock by kind of job, it took one run to
find what a week of profiles hadn't.

### Against PCSX2 on the same host: its renderer is its speed, and isn't ours

*Measured, 2026-12-01* ([speed.md](speed.md), "The yardstick"). PCSX2 2.8.2 runs Shadow of
the Colossus's opening at 213% of real speed and Gran Turismo 4's race at 512% with its
Vulkan renderer, where the realtime machine runs them at 84% and 76%. With its software
renderer it runs them at 66% and 177%: in Shadow of the Colossus, slower than ours. So a
renderer that draws by rules costs PCSX2 two thirds of its speed, and it looked as though
ours must cost us the same. It doesn't: with every draw, upload and palette load dropped our
scenes run at 96% and 86%. What holds them is the CPUs' side, where our EE and graphics
side do 2.7 and 5.7 times the work of its EE and VU1. Its thread for VU1, the counterpart
of our overlap, gives it 16% and 43%.

**Lesson:** three, all about measuring. The mark should have been taken when the plan first
asked for it. The first runs were wrong because the script stopped the program by a name it
didn't have, and they piled up under each other: a tool that's stopped is checked to have
stopped. And the first conclusion drawn from the mark, that the renderer was the largest
thing left for us, was another emulator's proportions read as ours; an hour's bound, the
drawing switched off, said otherwise before anything was designed on it.

### Real speed in the heavy scenes isn't behind any one door

*Measured, 2026-12-01* ([speed.md](speed.md), the two bounds after "The yardstick"). Work
switched off in the realtime machine, one part after another: all drawing, 96% of real speed
in Shadow of the Colossus and 86% in Gran Turismo 4; then what VU1 kicks, 104% and 94%; then
VU1's programs themselves, 135% and 124%, with the EE the limit. Expected was that one of
them, the renderer or the graphics side, would turn out to be most of the distance to
PCSX2's 213% and 512%. Each is a part. And VU1's programs cost the same 0.44 host seconds a
guest second in both scenes, which is PCSX2's figure for Shadow of the Colossus and three
times its figure for Gran Turismo 4.

**Lesson:** switching a part off takes an hour and bounds everything that could ever be
done to it. Three of those in a day settled what a week of building towards one of them
hadn't.

### A flag test after a long wait saw flags a pair too old

*Found by a test, 2026-12-01; the rule it broke is measured* ([vu-hardware.md](hardware/vu-hardware.md),
"Flags": a test sees the flags of an instruction four cycles after it). The VU keeps its
flags' history as a ring of eight entries, each placed by the cycle its pair ended on. A pair
that waits for a division or the EFU can end eight cycles after the pair before it, or
sixteen, and then it, or one of the two pairs after it, takes that pair's place in the ring.
A flag test in those next three pairs should see the flags from just before the wait, found
them gone, and took the newest older entry: flags a pair or more too old. The interpreter did
this, so the reference did, and the JIT matched it or read an entry older still.

It was found because the JIT was changed to write only the flags each entry's tests read:
one random program in the VU JIT's test, of 1,267,200 checks, then read a field that wasn't
there, where before both sides had read the same wrong entry or a right value by luck. Fixed
in `0cfac6b`: after a wait of four cycles or more the latest entry is kept where a test looks
when the ring has nothing old enough, and the ring is emptied. No recorded frame changed.

Asked of the console the next day (`scripts/vu-probe --only flags-after-wait`, 72 programs,
864 rounds): the delay is four cycles and not four pairs, and a test just after a wait sees
the flags from before it. The emulator matches every round; as it was before the fix, 18 of
the 72 programs differ from the console. A plain model of the history beside the interpreter
(`tests/vu/vu_jit_test.cpp`) found nothing else.

**Lesson:** a test that holds two engines to each other finds where they differ, not where
both are wrong the same way. This one had been wrong since the history was written, and
showed only when one side was made to depend on less.

### A second implementation on the console's suites: where we were behind

*Measured, 2026-12-02* ([pcsx2-compared.md](hardware/pcsx2-compared.md)). The probe programs
the console ran, run unchanged in PCSX2 2.8.2 and compared with the console's kept answers,
to judge this emulator by. Expected was confirmation. It gave that for the rules both share,
and three things that weren't expected:

- This emulator's AA1 was further from the console than it needed to be: the other had a
  third as many pixels wrong on `antialiased`, after sessions spent here fitting coverage.
- Bilinear filtering's rounding and fog's weight, listed as possibly new, aren't: the
  console's answer is reached there by both.
- A flag test after a wait, wrong here until the day before, and EATANxy's last bits, still
  wrong here.

**Lesson:** a second implementation is a check on ours that costs an afternoon, and it's
worth running before fitting, not after. And a rule on which it and we differ, with ours
matching the console, has only our own suites behind it: those want a second console most.

**And a rule for the project, Naomi's, the same day:** comparisons are to judge our own code,
not anyone else's, and what we build comes from our own measurements and is written by us.
The AA1 change read another emulator's source for its rule; it stays, with that said where
the rule is stated, and it isn't how the next one will be found.

### AA1's fringe, from PCSX2's source: which pixels, and the alpha test

*Read and then measured, 2026-12-02* ([gs-hardware.md](hardware/gs-hardware.md#antialiasing)).
PCSX2's software renderer scored better than this emulator on `antialiased`, so its edge code
was read. Its coverage is this page's too, a distance across the minor axis. What differed
was which pixels are drawn, and three things came of it:

- **Zero isn't nothing.** This emulator dropped a fringe pixel whose coverage rounded to 0.
  With ABE and an alpha of its own such a pixel blends at full strength, coverage playing no
  part: every one dropped was a pixel missing. With them kept, and a corner settled by the
  other two edges' tests, the blended cells of the two suites went from 180 pixels wrong
  to 4.
- **Coverage is the alpha the alpha test sees.** Keeping those pixels made PS2SDK's cube
  worse by a word, which looked like the rule failing. The cube draws under an alpha test
  against 0: on a PS2 the pixels that cover nothing fail it and are left alone. Moved ahead
  of the test, the frame went from 50 words wrong to 45. PCSX2 does this too.
- **A line's coverage stops at 127.**

A new suite, `antialiased-whole`, puts edges and lines exactly through pixel centres, which
random vertices hardly ever do, and an alpha test on the fringe: 1,519 of its pixels were
wrong before and 694 are now. It also shows the coverage's last step isn't either
emulator's, which is what's left.

**Lesson:** the one suite that got worse was the best evidence of the day. A regression in a
kept answer after a change that's right elsewhere is the hardware saying something else is
also true.

### EATAN is the manual's series after all, with π/4 cut and not rounded

*Measured, 2026-12-02* ([vu-hardware.md](hardware/vu-hardware.md#the-efus-results)). The
hardware page said a PS2's EATAN couldn't be the manual's series in t = (x − 1)/(x + 1),
because it was "near everywhere" and the series only near x = 1, and the emulator used the
host's arctangent. A sweep of 4,500 inputs says the opposite: below x = 1 a PS2's result is
*wrong* in just the way the series must be, off by a step or two of π/4's last place, which is
thousands of steps of a small result. The earlier look had measured error in steps of the
result over inputs mostly above 1, where both look alike.

EATANxy takes y and x apart, so with y = 1 + t and x = 1 − t the series' argument is whatever
is wanted, exactly. That gave t = 0, where the result is π/4 itself: `0x3F490FDA`, a step
under what the manual prints, the constant cut where the manual rounded it. With that one
step, the plain order (terms from the lowest, π/4 last) matches every result for t from −1/4
to 1/4. The emulator's three instructions went from 43, 119 and 118 of 480 results exact to
344, 351 and 349.

On the way there I said too much. After the first sweep I wrote, and committed, that the sum
was "wider than a float", from three results no single-precision order reproduced. One of the
three was the wrong π/4; the others are a real remainder near t = −1, where a PS2 does keep
something more, but most of what looked like width was one constant.

**Lesson:** an approximation's errors are its signature: asking where the console is *least*
accurate found the formula in one run. And the input that makes every term vanish is the one
to ask first, since it reads a constant straight off; three inputs' worth of surprise isn't a
mechanism until the simplest reading of each has been tried.

### An outside test suite, and why its output came out eight letters at a time

*Observed, 2026-12-02* ([testing.md](testing.md), "Someone else's tests"). ps2autotests is a
public set of small programs with a real PS2's printed output for each. Run in the emulator,
half of them printed lines cut to their first few characters: `lb +0:0000133a` for
`  lb +0: 0000133a 00001339 ffffffff ffffff89`.

Not a fault in the emulator. A program's write to the console goes to the IOP's file service
in two parts when its buffer doesn't start on a 16-byte boundary: the bytes before the
boundary inside the request, and the rest fetched from the EE afterwards. The BIOS's own
console driver returns 0 for every write, nothing taken, and the file service, seeing the
first part refused, never fetches the second. The tests were recorded under ps2link, whose
console driver takes what it's given. `--console-takes-writes` answers a write as taken, and
the lines come out whole.

With that, 39 of the 55 EE tests give the PS2's output in the reference and 36 in the
playable machine. What the rest found is in [plan.md](plan.md): a dozen small things nobody
here had asked the console about, and one that separates the playable machine from the
reference, a register read straight after the packet that sets it. Its console reads FCR0 as
`0x2E30` where this project's reads `0x2E20`, and gives the same 230 × 2^-31 for EATAN(0).

**Lesson:** this project's probes ask what it thought to ask. A suite written by someone
else, for another purpose, on another console, found sixteen things in an afternoon that a
month of its own probing hadn't touched.

### Two faults from the outside suite: a branch in a delay slot, and 64 cycles to the GS

*Observed against ps2autotests' recorded output, 2026-12-02.*

**A branch that is another branch's delay slot.** Not valid MIPS, and a PS2 does a definite
thing: the second branch runs as the first's slot, the first's target runs as the second's
slot, and then the second's target. The interpreter worked a branch's target out from "the
next instruction", which is the branch's own delay slot except in just this case, where it's
the first branch's target; so the second went somewhere else. A branch now goes from its own
address. The playable machine had the same answer and has the same fix: its JIT hands such a
pair to the interpreter.

**SIGLBLID read before the write arrived.** In the playable machine the GIF and the GS are
separate domains, and the GIF's writes took 64 EE cycles to reach the GS. A test that sends a
LABEL and reads SIGLBLID as its transfer ends read the old value; the reference, one domain,
didn't. That isn't a broken rule, the playable machine's time is approximate by design, but
it was a cheap one to put right: with 32 cycles or fewer the tests pass, 16 was taken, and no
scene is slower for it. Shadow of the Colossus's recorded frame moved with the timing and is
recorded again.

Left for a probe of our own: BC1T straight after a compare doesn't see the compare's result
on a PS2. The suite shows it does three instructions later; where exactly the line falls, by
instructions or by cycles, is ours to measure.

### Four more from the outside suite, two of them against the manual

*Observed in ps2autotests' recorded output, 2026-12-02; the roots measured on our console.*

- **SA counts bytes.** The emulator kept the shift amount in bits, as QFSRV uses it. MFSA
  shows what's really kept: a count of bytes, four bits of it. Nothing that only shifted
  could tell; a program that reads SA back, or writes it with MTSA from another's MFSA, can.
- **PDIVBW's remainder is whole.** This project's own hardware page said the remainder was
  sign-extended from 16 bits, from the manual's wording. By zero the remainder is the
  dividend, and a PS2 keeps all 32 bits.
- **PHMADH leaves the upper product behind.** The word of LO or HI above each sum takes the
  product of the pair's upper halfwords, inverted for PHMSBH: a by-product of the adder, in
  no manual, and written over what a program might have kept there.
- **RSQRT.S by zero ignores the zero's sign, and SQRT.S of −0 is +0.** The unit test said
  "follows the manual's table" and held the opposite. Asked of our own console, eleven pairs:
  the suite's console and ours agree.

Three of these sat behind unit tests that asserted the wrong thing, written from the manual
or from what seemed natural. They'd pass forever.

**Lesson:** a unit test written from the same reading as the code checks the reading, not
the machine. The ones worth most here are those a console answered.

### A branch in a delay slot, asked of our console: it goes by pairs, and my reading was wrong twice

*Measured, 2026-12-02* ([ee-hardware.md](hardware/ee-hardware.md#instructions)). The outside
suite's four branches in a row ended at the second target for BEQ and the fourth for BC1T.
I'd fixed the first by the textbook pipeline, each branch's slot being whatever runs next,
which gave the suite's answer for BEQ; and put the second down to BC1T not yet seeing the
compare before it.

Both wrong. Asked directly, 128 ways, a branch sees a compare's result at once. And two
branches in a row, forty ways, never run the first one's target at all, which the textbook
model has running as the second's slot: with the pair on an 8-byte boundary the second
behaves as if alone, and a word off it the second's target is taken with nothing between.
The kind of branch makes no difference; where the pair sits does. The suite's BEQ and BC1T
differ because its two functions put their chains at different places, not because the
instructions differ.

The textbook fix had passed the suite's test by landing on the right target for the wrong
reason. With the measured rule in, that test fails again, on what four in a row do, which
two in a row don't settle.

One case hung the console: J with a branch in its delay slot. `scripts/ps2link --reset`
brought it back.

**Lesson:** a test that reports one number can be passed by the wrong mechanism. The probe
marks which instructions ran, and that showed in one run what the final target had hidden.

### Runs of three and four branches: three rules by position, and the other console agrees

*Measured, 2026-12-02* ([ee-hardware.md](hardware/ee-hardware.md#instructions)). With Naomi's
leave, since a run of these had hung the console once: three and four taken branches in a
row, and the same with the compare straight before. Nothing hung.

Two in a row had looked like one rule by alignment. Longer runs show it's three, all about
pairs: the first of two branches in a pair is dropped; a branch that starts a pair in a
taken branch's slot takes over at once if its pair-mate isn't a branch; and if it is, both
are dropped and the earlier target stands. Four BEQ from a boundary end at the second
target, which is what ps2autotests recorded and what the textbook model also said, for
nothing like the same reason.

The suite's odd one, four BC1T ending at the fourth target, turned out not to be its
console's peculiarity. Ours does the same when the compare comes straight before the
branches, and ends at the second when it doesn't. So the two consoles agree on everything
either was asked, undefined behaviour included, though their FPUs report different
revisions. That case and one other, ten results of 120, aren't explained.

### MADD.S asked of our console: three findings, and only one of them about MADD

*Measured, 2026-12-02* ([ee-hardware.md](hardware/ee-hardware.md#floating-point)). The
outside suite's 66 differing lines of MADD.S and MSUB.S looked like one job. Asking the
console for the plain products and sums beside the multiply-accumulates split it in three.

MADD.S itself is simpler than the manual's pseudo-code, which the emulator had followed: it's
the ordinary add of the accumulator and the product, and the special cases the manual gives
(an exponent of 255 as overflow, a zero product leaving the accumulator) don't exist. Only an
overflowing product takes over. With the console's own products, that gives all of 43,250.

The second was in ADD.S, which a probe had already passed: a sum that underflows keeps its
fraction under an exponent of 0. The earlier probe never went near the bottom of the range.
VU1 does the same.

The third is the multiplier. I'd taken "truncated exactly" as settled, and the emulator's own
test says so in its name. 1.0 × x is one step under x in 99% of cases, x × 1.0 never, and
VU1 agrees. A truncated Booth multiplier explains the asymmetry and most of the cases, but
not all, so the emulator still multiplies exactly and the difference is on the Open list.
The lesson is the old one: a suite that passes says what it asked, and the adds and
multiplies here had only been asked easy questions.

### The VIF's edges: a cycle of 0 is only filling, seen from an odd side

*Measured, 2026-12-02* ([vif-hardware.md](hardware/vif-hardware.md#filling)). The outside
suite's STCYCL test differed in 88 lines, all with a CL or a WL of 0, where the emulator had
made WL 1 and filled from the row. Asked of our console, both turn out to be the filling
rule already measured, with nothing new in it: a WL of 0 never ends, so everything after the
first CL vectors is filled, and a CL of 0 reads nothing, so everything is. The fill is the
look-ahead as ever, which with a CL of 0 is the word after the code. The emulator's special
cases went, and one helper for WL took their place.

The suite also showed VIF0 and VIF1 disagreeing about NUM after an UNPACK of 256 with no
data, 0 and 256, which looked like a slip in the test until our console said the same.

### The performance counters turned out to be a second opinion on the EE's timing

*Measured, 2026-12-02* ([ee-hardware.md](hardware/ee-hardware.md#the-performance-counters)).
Asked for their registers' bits, the counters also gave something better: event 1 counts the
processor's cycles, the same every run, and events 12 and 13 its instructions. A loop of
1,541 instructions took 780 cycles on the console and 776 in the emulator, whose timing was
built from quite different measurements, of how long whole loops take against a timer. And
event 2 on counter 1 counts instructions issued two at a time, 771 of them, which is the
pairing the delay-slot work kept running into, read straight off the chip. Nothing uses
this yet. It could time single instructions to the cycle, where the timer probes average
over thousands.

### VU0's control registers: sixteen numbers, twelve registers

*Measured, 2026-12-02*
([vu-hardware.md](hardware/vu-hardware.md#the-control-registers-by-cfc2-and-ctc2)). The
outside suite showed masks the emulator hadn't got. Our console gave those and something
the manual doesn't say: registers 24 to 27 are 28 to 31 again. I found it by a write of a
test pattern to "reserved" register 24 that broke both VUs, which showed in VPU_STAT a few
lines later. A probe that writes patterns to reserved registers wants its effects looked
for everywhere, not only in the register written.

The suite's one remaining line here is a reset read back at once: its console and ours both
show the enable bits still set an instruction after the write that resets, and ours shows
them gone later. The emulator clears them with the write.

### The FPU's control registers: two registers under 32 numbers

*Measured, 2026-12-02* ([ee-hardware.md](hardware/ee-hardware.md#identity-and-reset)). CFC1
reads FCR0 by any number from 0 to 15 and FCR31 by any from 16 to 31, while CTC1 writes
FCR31 by 31 alone. The emulator read FCR0 by everything but 31. Reads are decoded by one bit
of the number and writes by all five, the opposite of VU0's control registers, where the
repeated numbers take writes too.

The outside suite's console reads `0x2E30` for FCR0 and for VU0's register 19 where ours
reads `0x2E20`, so its recorded text can never be matched whole by an emulator that follows
our console. `scripts/autotests` now counts a line that differs in that number alone apart
from a wrong one, so a console's difference doesn't hide in the list of faults.

### Runs of branches go by more than their place in a pair

*Measured, 2026-12-02* ([ee-hardware.md](hardware/ee-hardware.md#instructions),
`experiments/2026-12-02/branch-runs`). The one line left of the outside suite's
`cpu/ee_fpu/branchdelay` is four BC1T straight after a compare, which end at the fourth
target where the three rules by position say the second. I took the compare for the cause
and asked the console what else before the run does it. Any FPU instruction does, up to
three words before, and no integer one. That much looked like a fourth rule.

Then the same probe, rebuilt with a few more instructions around each case, answered 52 of
576 differently, each build steady from run to run. So the address matters. Some answers
had one instruction of a target run and then nothing more, and nine came back with a
register the compiler was keeping overwritten: the run had left for somewhere past the end
of its own case. A probe that put each run at a chosen word of a cache line, cold and warm,
had one run leave that way once in four, and then hung the console.

The first sign was lines of output with garbage for one number. I took those for an
interrupt landing in the run and masked interrupts, and they stayed: it wasn't noise, it
was the result. Garbled output from a probe of invalid code is an answer to read.

No fourth rule went in. A rule that fits one build's answers and not the next's isn't a
rule, and the state that decides, a cache line or the branch predictor's memory, isn't
something the emulator has. No game can depend on it either.

### FBRST's reset lands three pairs later, and a division doesn't hurry it

*Measured, 2026-12-02*
([vu-hardware.md](hardware/vu-hardware.md#the-control-registers-by-cfc2-and-ctc2)). The
enable bits written with a reset stay readable for the write's pair of instructions and
two more, then read 0. I expected a time, and put a DIV and its MFLO between write and
read to see 37 cycles pass: the bits were still set. It counts the EE's pipeline moving,
not the clock. The emulator has cycles and no count of pairs, so it still clears them with
the write, and the 30 results that show the delay stay listed as misses.

### The multiplier, a few rows at a time

*Measured, 2026-12-02* ([ee-hardware.md](hardware/ee-hardware.md#instructions),
`experiments/models/fpu-mul-rows.py`). Fitting the Booth model to products with every row
at work had stalled at 96%: a column to cut each row at, fitted row by row, moved nothing.
What moved it was asking for less. A second operand with one or two Booth digits below its
top leaves one or two rows at work, and a first operand chosen so the product ends just
above a step makes the result's last bit say how much those rows lost.

Every pair came out exact under a rule the whole products had hidden: the rows are added
in threes, and where two groups meet the low columns of one don't carry into the other.
Triples then showed digit 7's missing 1 isn't missing. It is dropped alone and kept when a
lost carry arrives with it, as two inputs to an adder whose sum bit isn't kept.

Two things I got wrong on the way. Cutting a running total at a column changes nothing by
itself, since only a carry that fails to form can change the result, and I scored a dozen
variants that were the same model before seeing it. And the grouped rule, exact on 45,000
products of one and two rows, does no better than the old one on whole products: fitting
the parts well says little about how they're joined. The tree isn't found, and the
emulator still multiplies exactly.

### The outside suite's IOP tests all pass

*Observed, 2026-12-02* ([testing.md](testing.md), "Someone else's tests"). The 23 tests for
the IOP are modules, and needed only a dozen lines of EE program to load them through the
BIOS. All 23 gave the console's text at the first run, in both machines: the R3000's
arithmetic, loads, branches and delays, and the kernel's threads, event flags, message
boxes, pools and interrupts. I'd guessed they held as many faults as the EE's half, which
found a dozen. The difference is likely that the IOP's kernel is the BIOS's own code
running on a simple CPU, where the EE's tests reach the FPU, the VUs and the GIF, which
are this project's models.

### Format 0x3F is PSMT4's places and PSMT4HH's and HL's bits at once

*Measured, 2026-12-02* ([gs-hardware.md](hardware/gs-hardware.md), "Z formats as textures,
and formats that aren't"). Ōkami's transfer in a format the manual doesn't list had looked
like noise: 124 top bytes in a corner, from random words. Sending it data whose every nibble
held a digit of its own position showed the rule at the first try. Each pixel takes a whole
32-bit word of the data, is placed where PSMT4 would put it, and its low nibble goes to both
halves of the top byte of the word there. The format's number has every bit set, and it reads
as though each bit had switched its own piece on: PSMT4's addressing, and the top byte's two
nibble writes together. The lesson is the multiplier's again: random data hides a rule that
data counting its own position shows.

### AA1's fringe is a stepper's leftovers, not a distance

*Measured, 2026-12-02* ([gs-hardware.md](hardware/gs-hardware.md), "Antialiasing"). The
fringe's coverage had been taken for a distance, 128 less 128 times how far the pixel's centre
is outside the edge, and it was one off in a pixel of every twelve with no pattern anyone
could see in random triangles. One long edge at a time showed three things at once. The error
was a sawtooth four columns long, a sixteenth of a step a column, whatever the slope: coverage
is counted in 1/2^11 of a pixel, and a column's centre is taken k/2048 short of where it is,
k its place in a group of four. Edges that move one sixteenth of a pixel down the whole frame
changed coverage every 32 rows exactly, not every 32.45: the slope is rounded to 1/2^17 of a
pixel a row. And some of those changed on odd rows only, 34 rows and 32 apart: rows are
stepped in pairs, the odd one from the even one by the slope rounded to 1/2^11. Together,
with a start fitted to each edge, they give every one of 11,904 fringe pixels on upright
edges, where the distance rule gave 84%. The fringe is what the GS's edge stepper and its
groups of pixels leave behind, to the bit. A shallow edge isn't the same turned round, which
I'd assumed it would be: its groups of four run along the edge.

### A counter kept in a device changes the form of every saved state

*Observed, 2026-12-04.* The ps2mcp target wanted to know how often the controller is asked
what's pressed, and the count went into the pad. The pad is saved as its bytes, so every
state saved before was refused ("a list is too long"), and the scenes' check, which starts
from kept states, was what said so: no unit test did. What only something outside the
machine wants to know is kept outside what's saved, here in the SIO2 beside the pad, as the
GS keeps its count of display register writes.

The same day, the same trap in another form: the EE's state is saved as its bytes, and a
second pointer added to it, to a debugger outside, made it longer. There is one pointer
now, to everything that watches from outside, where the first had been; the EE saves it as
none and keeps its own through a load, so a state never carries an address.

### A machine moved after it's made hangs early in its boot

*Observed, 2026-12-04, not explained.* A `Ps2` made and then moved into a
`std::optional` stopped making progress a tenth of a second into the BIOS's boot. Made
where it stays, it boots. Some part keeps the address of another from the making. The
target makes its machines in place ([ps2mcp-target.md](ps2mcp-target.md)); nothing else
moves one.

### An interrupt enabled before its handler is added stops the kernel

*Observed in the emulator, 2026-12-04; not asked of a console.* ps2mcp's `pad_test`
enables the vertical blank's interrupt and then adds its handler. With the interrupt
already waiting, the kernel prints "# INTC(2) Handler does not exist." and reaches a
`break` at `0x80000dc0`. On a console under ps2mcp the loader's own handler is there to
take it, so the test passes there. What a console with no handler does is open in
[ee-hardware.md](hardware/ee-hardware.md#open): asking could hang it.

### A VIF's writes wait for the VU's own loads, and the old timing rule was that

*Measured, 2026-12-04* (`experiments/2026-12-04/vif-joint/`, on both VIFs; kept as the
`vif-timing-4` suite). Looking for one model of the DMA and the VIFs, a sampler was sent to the
VU that loads one cell of its memory on every cycle while a stream of UNPACKs writes counts to
the cell: the VU as a clock for the VIF. On the console not one write landed while it ran,
2,000 cycles on VU1. A VIF's write to the VU's memory waits for a cycle the VU's program isn't
using it, a load or a store; with a load every other cycle the writes go on at their own pace.

So the probe was turned round (`scan.py`): a program of NOPs and then one group of loads,
entered so its first load falls on any cycle wanted, one cycle a run, nothing disturbed
before it. What it showed:

- **An UNPACK's code takes 2 cycles and each vector 2,** whatever the format: a V4-32's
  four words and an S-32's one alike, read or filled. A NOP takes 1. One vector a code lands
  every 4 cycles in every format; 3 V4-32 vectors, 4 V3-32, 6 V2-32 and 12 S-32, each with
  one S-32 behind, land that S-32 at cycles 12, 14, 18 and 30, which is 2 + 2n + 4.
- **The rule this replaces, a word a cycle, was the loads' doing.** The `vif-timing`
  suites time B's vectors with loads on cycles in a row, and those loads hold the writes:
  2 cycles a vector with the writes held gets 98.7% and 96.7% of the suites' loads on VIF0
  and VIF1 in a model, and 92.4% and 88.7% without the wait. It had read as three cycles a
  vector of three words.
- **VIF0's next burst of 8 quadwords comes about 38 cycles after it takes the sixth of the
  burst before,** which leaves the FIFO the two a VIF holds ahead; a long V4-32 goes 48
  cycles a burst from the first. **VIF1's bursts begin about 40 cycles apart** while its
  FIFO of 16 has room.
- **The slow first bursts `vpu-stat-probe` sees are its own polling.** Its EE reads
  VPU_STAT, VIF0_STAT and D0_CHCR in a loop and sees bursts about 125 cycles apart at first;
  with the EE reading nothing they're 48 apart from the start. That was what no fit of the
  end times and the loads together could find (the VIF page's Open list had it for a week).
- **Runs differ**, VIF1's by 2 cycles from the start and either VIF's by more after the
  first burst, and once in a few hundred loads one returns an older count than its
  neighbours.

In the emulator the new times showed two places a VU could run ahead of its VIF, both there
before. A VU's event at the same time as its VIF's, fired first, found the VIF's event "not
after now" and ran a whole burst, past writes the VIF was about to make: it now comes back
behind the VIF's. And VIF0, done with a burst whose successor the channel from the DMAC hadn't
brought yet, left with no event at all, so VU0 ran 128 cycles on: it now keeps an event at
the time the burst is due.

### Three days of accuracy work cost a tenth to a quarter of the speed, and nothing said so

*Measured 2026-12-04, traced 2026-12-06* ([speed.md](speed.md#where-it-stands)). A pass over
the documents ran the benchmark to check the README's table, dated 2026-12-01, and six of the
eight scenes came out clearly slower: Gran Turismo 4 at 47% for 62%, Shadow of the Colossus
at 42% for 52%, Katamari Damacy at 105% for 131%, Tekken Tag Tournament at 111% for 133%, and
realtime down with them. `scripts/check` runs these scenes after every change, but it checked
their last frames and not their speed, so each change passed.

Building old commits beside the present one and timing three scenes with each found it in
eleven builds, and it was two things:

- **The divider.** Dividing as a console does (c84026b, then 03a0435 for roots) steps 24 times
  through a table where one host division had done, and a reciprocal root steps twice and
  first finds a root a bit at a time. It took Gran Turismo 4 from 61% to 49% and Tekken Tag
  Tournament from 133% to about 110%, all of it in the vector units: games divide and
  normalise there a few million times a second. The guess had been the EE's FPU, which turned
  out not to matter. The stepping settles only a result's last place, which the playable
  emulator's fast floats were never held to, so they take the result cut again and the
  reference steps. That gave back about nine points of Gran Turismo 4's fourteen.
- **The VIFs' timing** (a2fa18c), about two and a half points: a vector's write now brings
  the VU's program up to the cycle before it, to see whether that cycle loads, and then to
  the write, two short runs of compiled code where there was one. Left as it is: it's what
  was measured, and half of it is the most a cheaper way could give.

About three points of Gran Turismo 4's fourteen are in neither, spread over the other
commits. The lesson was the check's, that a number nobody compares drifts, and
`scripts/check` now holds each scene's cost to a recorded one.

### A full shader cache made every start on the GPU compile for 21 seconds

*Measured, 2026-12-06.* The probes' stage of `scripts/check --full` took 22 minutes where its
script says four. The reference's pass was two and a half of them, as written; the other 19
were the pass through the JIT and Vulkan, 11 of them `gs-probe`, which starts `gs-replay` once
for each of its 147 suites. One start took 21.5 seconds on the GPU against 0.03 on the CPU,
the same the second time, and all of it the process's own work: stopped in a debugger, it was
in NVIDIA's compiler under `vkCreateComputePipelines`, compiling the drawing shader. The
driver keeps what it compiles in `~/.cache/nvidia`, and that folder stood at 1.07 GB, its limit
of a gigabyte: a month of changes to the shader had filled it, and a full cache takes nothing
more and says nothing. Given an empty folder for it (`__GL_SHADER_DISK_CACHE_PATH`) the second
start took 0.26 seconds. This is also the 21 seconds a machine on the GPU took to make for
ps2mcp on 2026-12-04 ([ps2mcp-target.md](ps2mcp-target.md)), where the full cache was seen and
not followed up.

The emulator now keeps each pipeline itself, in a `VkPipelineCache` saved under
`~/.cache/ps2emu/pipelines` by a hash of the shader, the device and its driver
(`VulkanContext::make_pipeline`), and a start
takes 0.3 seconds whatever state the driver's cache is in. The lesson is that a cache someone
else keeps can stop working with no error, and the sign is only that the second run is as slow
as the first. The probes' stage takes 4:35 for 21:51, and the everyday check's stages that draw
on the GPU are each some 40 seconds to a minute shorter.

## Still unexplained

Each part's open questions are kept with what's known of it:

- The EE's, which are in [ee-hardware.md](hardware/ee-hardware.md#open).
- The vector units', which are in [vu-hardware.md](hardware/vu-hardware.md#open).
- The VIFs', the GIF's and DMA's, which are in [vif-hardware.md](hardware/vif-hardware.md#open).
- The GS's, which are in [gs-hardware.md](hardware/gs-hardware.md#open).
- The IPU's, which are in [ipu-hardware.md](hardware/ipu-hardware.md#open).
- The IOP's, which are in [iop-hardware.md](hardware/iop-hardware.md#open).
- The SPU2's, which are in [spu2-hardware.md](hardware/spu2-hardware.md#open).

### AA1's fringe is a block stepper's, and only some edges use it

*Measured, 2026-12-02* ([gs-hardware.md](hardware/gs-hardware.md#antialiasing)). Asking the
console about one long edge at a time turned AA1's coverage from a distance into machinery:
the slope held to 1/2^17 of a pixel, a line through the edge's outermost vertex, pixels in
blocks of four columns and two rows with one on the line and the others reckoned from it by a
coarser slope, and a pixel across that's 2,047/2,048 of one unless the edge's length is a power
of two. With nothing fitted it gives every fringe pixel of 48 edges 4,096 sixteenths high and
98.8% or more elsewhere.

Three things weren't expected. Edges exactly 256 rows high, meant only to pin where the
stepping starts, were the ones that showed the shortfall across comes and goes with the
height. The start that had looked like "a little under the true line" was the line itself,
once columns were counted from a group's third and not its first. And the rule is for two
kinds of edge only: on whole triangles it beats distance for a steep edge that's the
triangle's tallest and a shallow one that isn't, and loses to it for the other two, so a
console steps those some other way. The emulator uses the rule where it holds: `antialiased`
145 pixels off to 85, `antialiased-2` 491 to 466, `antialiased-whole` 694 to 639,
`game-primitives` 374 to 344.

A lesson for the probes: a long edge alone says nothing of which edges share its rule. The
whole-triangle set, classed by edge, is what showed where to use it.

### AA1 steps each kind of edge its own way, and one from a vertex that isn't on it

*Measured, 2026-12-02* ([gs-hardware.md](hardware/gs-hardware.md#antialiasing)). The two
kinds of edge the blocks' rule didn't fit have rules of their own. A shallow edge that's the
triangle's tallest is the plainest of all: one line from its inner end, the slope cut toward
0. A steep edge that isn't the tallest pairs its rows from the middle vertex and rounds its
slope one way or the other by which of its ends is outermost.

What wasn't expected is where that steep edge's line is exact: at the row of the triangle's
opposite vertex, hundreds of rows off the edge's own end. Random edges had only shown starts
scattered by half a pixel's two-thousandth either way. Holding one edge still and moving the
third vertex alone, up frame by frame and across band by band, turned the scatter into two
straight lines: the slope's rounding times the rows from that vertex, and a much smaller
step for each pixel across from it, which depends on the edge's height and isn't explained.

With all four kinds in, `antialiased` is 80 pixels off, `antialiased-2` 459,
`antialiased-whole` 543 and `game-primitives` 344; on whole triangles 64 pixels across, 337
of 14,919 fringe pixels differ where 582 did under distance alone for the two kinds.

The probe lesson again, sharper: when a value scatters across random cases, fix the case and
move one input.

### The divider's first subtraction is exact, and a fitted table stands in for its rule

*Measured and fitted, 2026-12-02* ([vu-hardware.md](hardware/vu-hardware.md#the-divider)).
Division was the widest gap left outside the GS: half of all quotients one off a console's.
Two things moved it. Starting the two-word remainder from an exact N − D made a model's
results turn at sharp divisors, as a console's do. And letting the digit be any function of
the two words' top bits, found by changing a table an entry at a time, gave 97% to 99% of a
console's quotients where thresholds on the words' sum stop at 93%.

The table is in the emulator as a fit, said to be one where it stands: Naomi's call was to
take near-100% now and come back for the rule with what the rest teaches. `values-div` went
from about half its results off to 9 of 480.

Two side finds. The EFU's reciprocals were still the host's float division, though the
console's EFU was measured to share the divider on 2026-11-28: routed through it, ERCPR went
from 64 results off to 11 and ERSADD from 77 to 15. And the `values-` suites counted four
blocks of 120 results, so they read "4 of 4 differ" at one result wrong or at all of them;
they count results now, which is what showed the EFU's gap.

The square root took the same turn an hour later. A console's root is the cut one or one
more, and one more when the next root is close: one threshold on the distance to the next
root's square, fitted to 128,000 roots, tells 94 in 100, where cutting told 76. Six suites
that lean on it (SQRT, RSQRT, ESQRT, ERSQRT, ELENG, ERLENG) went from a fifth or a quarter
of their results off to between 5% and 7%.

EEXP was an order of addition. The console adds the series' terms from E1·x up and the 1
last, where the emulator had the 1 first: 86% of 6,000 results exact for a third, found by
trying every order against the console's answers rather than reasoning about which it
would be.

### FBRST's late clear is a count of instructions that a cache miss cuts short

*Measured, 2026-12-02* ([vu-hardware.md](hardware/vu-hardware.md#the-control-registers-by-cfc2-and-ctc2)).
A reset through FBRST leaves the enables reading as written for five instructions, and the
emulator cleared them at once, having "no count of the EE's pairs to go by". The reading
instruction's address is that count, in a straight run of code. Putting it in fixed our own
suite and broke ps2autotests' line for the same register, where another console reads the
bits cleared two instructions after its write.

The two agree once time is let in. That test's code runs once, cold, and the reference
emulator's own clock showed a miss of the instruction cache between its write and its read:
43 cycles. On this project's console the one read that had shown the bits set after a DIV's
37 cycles showed them cleared on the next run, when the probe's code had moved and the read
missed the cache: 79 cycles. So the count holds for a wait of 37 cycles and not for 43, and
the emulator's bound is 40. The suite and ps2autotests' test both match now.

It was the reference's cache model that explained another console's answer: a case for
keeping the measured timing even where nothing seems to depend on it.

### The performance counters' pairs came out of the timing model untouched

*Built, 2026-12-02* ([ee-hardware.md](hardware/ee-hardware.md#the-performance-counters)).
Counting instructions for events 12 and 13 and branches gave the console's 1,541, 1,285 and
256 at the first try. Event 2 was the check worth having: the console counts 2 instructions
issued alone and 771 pairs over that loop, and the reference's pairing rule, written from
timing measurements months before and never told about these counters, gives 2 and 769.
The two pairs short, like the four cycles short on event 1, sit after the write that stops
the counting.

### Gran Turismo 4's film errors were a chain that didn't end

*Measured and built, 2026-12-02* ([ipu-hardware.md](hardware/ipu-hardware.md#channel-4-in-chain-mode-and-resuming-it)).
The BDEC errors in Gran Turismo 4's menu films, 19 a second, weren't the IPU's decoding. All
of them fell in one picture, at one place in the ring of 64 chunks the game streams a film
through, each time round: a B picture that stopped after 20 slices and went on with 26 slices
of a P picture from a second earlier. The game had stopped reading the disc. Its ring is a
DMA chain of REF tags, and the game marks the newest chunk by making its tag a REFE, so the
channel ends there until more is written. Around every picture it also stops the chain, uses
the channel in normal mode to send the picture for its colours, and starts the chain again
with the CHCR it read when it stopped. The emulator kept what a tag said in a latch of its
own, which the normal transfer cleared, so a REFE in flight across a picture's end no longer
ended anything: the channel ran on round the ring through old data, the game's count of what
was left to decode never fell, and it never read more.

Asked on the console, CHCR's TAG field is the whole of it: a chain started partway through a
tag's data ends or goes on as TAG says as written, whatever the tag was. November's
measurement had said the opposite, from one case that turned out to have stopped between two
tags. That case only made sense once the same day's second finding was in: channel 4 sends
the IPU 8 quadwords when its input is empty, not one as each is used, and the 8 stop at the
end of a tag's data. With both built the films play on, the game reads the disc again, and
no BDEC error is left in its menus, so the IPU's staying busy after an error could go in too
without stalling it.

### EEXP and EATAN add their constant before their last term

*Measured and built, 2026-12-02* ([vu-hardware.md](hardware/vu-hardware.md#the-efus-results)).
EEXP matched a console in 86% of results and EATAN in 80%, and both looked like last-bit
work: a divider's fit, a multiplier's lost carry. Neither was the cause. EEXP's result is
1 / S⁴, so a step of the sum S moves it four steps, and a console's result says what S was.
Of 829 misses, 617 were a sum exactly one step high, never low, and they came when the bits
shifted out as the 1 was added were small: the terms had lost something at the sum's own
scale, so the 1 was already in before the adding was over. Trying all 10,395 ways of adding
seven parts in pairs took eleven seconds and left one: the five lowest terms, then the 1,
then the sixth term. EATAN does the same, seven terms, π/4, then the eighth, found the same
way among 181,440 orders. That's a pipeline's shape, the constant entering a stage before
the last product is ready.

It also explained away an earlier finding. Near t = −1 EATAN had seemed to keep more of its
sum than a float holds; with the right order it keeps a float's worth like everything else.
The kept suites went from 381 to 469 of 480 for EEXP and from 392, 385 and 384 to 477,
479 and 474 for the three EATANs. The lesson is the divider's in reverse: when a result is nearly right, count
which way the misses lean before blaming the deepest part.

### VU0's extra 46 cycles were the measuring loop's

*Measured, 2026-12-02* ([vu-hardware.md](hardware/vu-hardware.md#vu0)). Since November some
timing programs had come out about 46 cycles longer on VU0 than on VU1, by no rule anyone
could find: one ADD a round paid it, two didn't. The programs were all 32 rounds long. Run at
every length from 0 to 63, the time isn't a line: the EE's poll of VPU_STAT adds one of two
amounts about 50 cycles apart, by where in a ten-cycle pattern the program ends, and 32 rounds
of one kind landed high where another landed low. Underneath, every kind of round costs on
VU0 exactly what it costs on VU1. A timing read from one length is good to about 60 cycles;
a cost a round has to come from several lengths. The same holds for VU1's suites, whose
pattern repeats every 11.

### A modelled multiplier told the EFU's products which way round they go

*Measured and built, 2026-12-02* ([ee-hardware.md](hardware/ee-hardware.md#floating-point),
[vu-hardware.md](hardware/vu-hardware.md#the-efus-results)). A PS2's multiplier isn't
symmetric: x × 1.0 is x and 1.0 × x is mostly a step under, by the second operand's Booth
digits. The emulator had multiplied exactly because the model of that was 96% right on the
hardest products and nobody had found the rest. Put in as a fit all the same, it took
`fpu-arithmetic` from 93.8% to 99.7% and cost no speed, since the loss shows only where a
product's low bits are small and is worked out only then.

The surprise was ESIN, which went from 479 of 480 to 4. Its first term had been written
1.0 × x, and its powers started from 1.0 × x too: right when products were exact, a step off
everywhere once they weren't. So the asymmetry is a probe in itself. Trying each of the EFU's
products both ways round against a console's answers picked one arrangement out of 32,768
for EATAN, 2,074 of 2,075 at t set exactly where it had been 1,892, and ESIN is all 480.
What had been put down to "the multiplier's last bit" in the EFU was mostly that. And it
changed pictures: Disgaea's demo battle shows a distance of 5 dm where it showed 6.

### The divider's digit goes by the digit before, and the square root uses the same table

*Fitted and built, 2026-12-02* ([vu-hardware.md](hardware/vu-hardware.md#the-divider)). The
table that stood in for the divider's rule, the digit by the top bits of the remainder's two
words, had stuck at 97% and more data didn't move it. A hand trace earlier in the day had
seen the same remainder take different digits after +1 and after −1, and the search meant to
confirm that never finished. Putting the last digit into the table's index took a minute
and gave 99.8% on quotients held out. Nothing else added to the index helps, and two
mechanisms that would explain a dependence on the last digit each scored no better than
thresholds, so the table says what and not why.

The better evidence came free. A square root steps as a division does with the root so far
in the divisor's place, and the division's table, never shown a root, gets 99.6% of a
console's 128,000 roots, where a threshold fitted to roots themselves got 94%. A fit that
predicts a different operation is describing the hardware. In the kept suites DIV is exact,
the roots and reciprocals 476 to 480 of 480, EATAN's three suites exact, and `p-eexp`
matches at last.

### The GS doesn't hold an interpolated value to its vertices' values

*Measured from kept suites and built, 2026-12-02* ([gs-hardware.md](hardware/gs-hardware.md#gouraud-colour)).
Both renderers held every stepped value, colour, fog, depth and texture coordinates, to the
smallest and largest of the vertices', on the reasoning that rounding might otherwise step
just past them. A console does step past them. Classing the Gouraud rule's misses in the two
worst ramp suites showed every one on a triangle whose leftmost vertex was its lowest, most
with the rule's own value a little under a whole number: the rule was right and the holding
was the fault. Across the ramp suites the value falls outside the vertices' in 885 pixels
and the console gives the unheld one in all 885.

Taking the holding off colour moved 13 suites, all for the better; off lines' colour 5 more,
off depth 6, off U, V, S and T 3, and off Q, which was kept at first as a guard against a Q
of zero, another 61 pixels of `game-primitives`. Seven suites became exact and none got
worse. The lesson is the method's: before looking for a finer rule in the last tenth of a
percent, class the misses by everything cheap, because a guard added for safety looks just
like missing precision until the misses are seen to share a shape.

### Gouraud's last steps were the anchor's products, cut to 10 bits

*Measured from kept suites and built, 2026-12-02* ([gs-hardware.md](hardware/gs-hardware.md#gouraud-colour)).
With the holding gone, every miss the Gouraud rule had left showed the same thing when
classed: the rule's value within a 1/1024th of a whole number, on the wrong side. The
gradients were already cut to 10 bits, so the suspect was the one place a finer number came
in, the anchor's products of those gradients with the distances from the leftmost vertex,
which are in sixteenths of a pixel. Cutting the product across toward zero cleared half.
The product down wanted cutting up in some pairs of rows and not in others, and no single
rounding fitted; working out for each pair of rows the range the product must lie in, and
tallying by everything to hand, showed it going away from zero when the vertex is on an
even row and toward zero on an odd one. The ramp suites' 1,216 misses became 26, and 22
suites became exact at once, among them `fog`, `dithering`, `texture-functions` and both
`reciprocal-sweep`s, none of which was thought to be about colour's anchor.

Putting numbers on what the console's answer allows, a range for each pair of rows, found
in an hour what scoring candidate roundings one after another hadn't: the candidates were
all wrong in the same way, and only the ranges said how.

### The anchor's product down goes to the nearest anchor row, and the odd rule was that

*Later the same day.* The rule above had the product down cut away from zero from an even
row and toward zero from an odd one, turning over at the vertex's row, and 26 values were
left. All 24 in `diagonal-ramps-steep` were on the one pair of rows above the vertex, and
said the turning over was wrong: the rounding goes by whether the anchors are on the pairs'
top or bottom rows, not by which side of the vertex a row is. Written out, that is one
plain thing: the product is taken from the vertex to the anchor row that is its own row of
pixels or the next, and cut toward zero; every row beyond adds a whole step. An odd-looking
rule with a parity in it was a plain rule seen from the wrong origin. Every Gouraud triangle
suite is exact with it, and the renderers lost the second number they'd been given.

### GIF_CNT's "VU address" is a count of PATH3's quadwords

*Measured and built, 2026-12-02* ([vif-hardware.md](hardware/vif-hardware.md#the-gif)). The
last seven differences of `gif-dma` were GIF_CNT's upper ten bits, which the manual calls an
address in VU1's memory and which crept up from test to test, by 3, 2, 2, 3, 2 and 2, with
nothing touching VU1. A probe changing one thing at a time (reads again and again, waits,
resets, longer packets, packets left open) showed it adds one for every quadword the GIF
takes from PATH3, whatever else happens, and one more while the GIF waits for a tag inside a
packet, which the tag then doesn't add. The 3s were the packets left open. Its value at any
moment is the console's history since power on, so the suite now holds it from its first
reading. The field used the place of a number the GIF's saved state carried and never set,
so states saved before still load.

### TADR waits at a CNT's tag until the data has gone

*Measured before, built 2026-12-02* ([ipu-hardware.md](hardware/ipu-hardware.md#channel-4-in-chain-mode-and-resuming-it)).
The emulator moved TADR past a CNT's data as it read the tag, which nothing could tell from
the console's way until a chain was stopped inside that data and started again as a REF:
the console reads the CNT's tag a second time and sends its data again, and the emulator
went on to the next tag. Keeping TADR at the tag wanted the channel to know a CNT was in
flight, and whether a start with nothing in flight should go by CHCR's TAG too decided how:
asked, the console reads the tag at TADR then whatever TAG says, so the two cases are
different and the channel carries a flag, in what had been padding of its saved state.

### An emptied IPU stream still shows a word of it, two 64s ahead

*Measured and built 2026-12-02* ([ipu-hardware.md](hardware/ipu-hardware.md#channel-4-in-chain-mode-and-resuming-it)).
Channel 4 stops dead at a CALL or a RET, which made `chains`' sixteen FDECs wait as the
console's do, and left one word different in each: the stale result. The console's wasn't the
last FDEC's, but the word before it. Asked with numbered words, a reset or a BCLR turns out
to leave IPU_CMD and IPU_TOP showing the first word of the 64 bits two 64s past the ones
being read, which says the decoder takes its stream in 64s and holds two ahead. It only
looked like "the word before" because the case before had read to its data's end.

### A block's place counter is 7 bits, and carries into the block number

*Measured and built 2026-12-02* ([ipu-hardware.md](hardware/ipu-hardware.md#a-block-whose-coefficients-run-past-the-64th)).
One case of `bdec-overflow` had stood as "a PS2 puts something in the next block, by no rule
found". One case can't show a rule; thirty did at once. A coefficient 128 places from its
block's start is the first of the next block, the 64 before it are dropped, and every later
block of the macroblock moves one place on, so a coded block's samples can come out a block
late, or as chroma, or not at all. Twice in a macroblock and the IPU sends it and never
finishes. A lone odd result is worth a sweep around it before it is called ruleless.

### A filled vector doesn't wait for its look-ahead

*Measured and built 2026-12-02* ([vif-hardware.md](hardware/vif-hardware.md#filling)). Two
filled V3-32 vectors had stood as "why, isn't known": they held the vector before's z where
the next vector's x should be. Numbering every element and sliding the UNPACK along by NOPs
showed it happens where the look-ahead begins a quadword the DMA hasn't delivered: the VIF
fills from what it last read and goes on. So what a filled vector holds can depend on timing,
and the cases where it does give a yes or no on whether the FIFO was empty at a known word,
a sharper reading of the DMA's pace than the load times the timing suites use.

### The starved look-aheads show the DMA's bursts, and the timing model can't take them

*Measured 2026-12-03* ([vif-hardware.md](hardware/vif-hardware.md#filling)). Asked for 916
look-aheads at quadwords' starts, a V4-32 UNPACK with one vector filled behind each read
starves at every eighth quadword of the transfer and hardly anywhere else: the bursts of 8
show through directly. A filled vector at 1 cycle and each burst asked for 9 cycles sooner
gives 895 of the 916, and takes 50 tests from `vif-timing-3`. The emulator stays as it was,
at 882. A lone setting moved to suit one suite costs another; the pace wants one model
fitted to all of them.

### A forbidden escape leaves the stream where it began

*Measured and built 2026-12-02* ([ipu-hardware.md](hardware/ipu-hardware.md)). An escape
with a level of 0 is an error, and BP afterwards is at the escape's first bit, not past its
24: the IPU looks at the whole code before it takes any of it. It was `bdec-edges`' last
case and the IPU family's last suite.

### Depth's reciprocal isn't rounded at any threshold

*Found 2026-12-03* ([gs-hardware.md](hardware/gs-hardware.md#open)). The depth suites' last
320 pixels are three ramps, each an area's 32-bit reciprocal one off in its last bit. With
the setup table's 256 entries and 119 areas measured in November, 378 areas are known to
take the value just under 1/d or just over: no threshold on what lies between parts them
(358 at best), and two areas at the same fraction go opposite ways. The table's unexplained
"under" column and depth's rounding are one question, about a reciprocal worked out in
steps.

### Which of a diamond's edges are outside depends on the line's longer axis

*Measured before, found 2026-12-03* ([gs-hardware.md](hardware/gs-hardware.md#lines)). The
rule had the diamond's right-hand edges outside, with one line in 256 against it. Listing
every end the kept suites put exactly on an edge, nine where it decides, showed the lines
longer across than down wanting the lower edges outside instead, and the one odd line was
simply the first of those to start on an upper right edge. The BIOS menu's orbs, drawn with
lines, moved by 166 pixels.

### A line's colour blocks start at the first pixel it draws, not the first it reaches

*Measured before, found 2026-12-03* ([gs-hardware.md](hardware/gs-hardware.md#lines)). One
line in `gouraud-lines` held 91 of the suite's 93 misses and was put down to its crossing a
row. The bounds the misses put on the console's values said otherwise: every one fitted the
same blocks moved two pixels left. The line starts three sixteenths past pixel 21's sample
point, inside its diamond, so it draws 21 without reaching it, and the blocks count from
there. The same holds down a column, and a line exactly diagonal is coloured along its row.

### A sprite's first Q sets its fixed point though nothing is divided by it

*Measured 2026-12-03* ([gs-hardware.md](hardware/gs-hardware.md#s-t-and-q)). A sprite divides
S and T by its second vertex's Q, so its first vertex's was taken to be ignored. One sprite in
`game-primitives-2` drew a row from the texel before, where the rule's V was 30 exactly; held
at the exponent of its first vertex's Q, the largest value it had, V falls just short. Asked
outright with `sprite-first-q`, where the first Q runs from an eighth of the second to 64
times it: 17,608 pixels differed with it ignored, none with it counted. A game that leaves a
stale Q in RGBAQ before a sprite's first vertex loses texture precision by it.

### Pitch modulation goes by the voice before's output of two samples ago

*Measured and built 2026-12-03* ([spu2-hardware.md](hardware/spu2-hardware.md#pitch-modulation)).
The one modulated test kept had stood at 75 of 397 readings off, with a guess that the
modulating output was "a sample late or early". Trying each delay against it took minutes: two
samples and three both matched it exactly, as its wave of 56 samples a round is too slow to
part them. A suite with waves of 4 and 8 samples a round settled it at two. Games' census had
seen modulation four times.

### Depth's reciprocal follows a line with a whole-number slope

*Found 2026-12-03* ([gs-hardware.md](hardware/gs-hardware.md#depth)). No threshold parted
the areas whose 32-bit reciprocal is under 1/d from those over, so the console was asked for
many more: 46,000 areas, six ramps each, at six areas a second. Three guesses fell first.
Newton's steps from the setup table's entry can't be it, since they would correct the
entry's own error and the console keeps it at every bucket's centre (256 of 256). A series
from the entry got fewer areas than rounding. Then a dense scan of three buckets showed the
turning point drifting in a straight line across each, at 0.45, 0.21 and 0.01 of a last
place a bucket: exactly what the true slope, in last places a bucket, lacks to the next
whole number. Twenty more buckets agreed, and a free fit put 162 of 163 slopes within a
tenth of a whole number. The curve on top of the line is exact to the cube. Which whole
number a bucket takes, and its offset, follow no formula tried and were read off the
console for all 256; a scatter of 0.04 of a last place is left unexplained. The rule gets
97% of areas where rounding got 89%, and made `depth-ramps` and `z-step-ramps-2` exact.
The scan's last buckets hung, not on the console but on the script picking areas at
random where almost none are a width times a height.

## The emulator's displays have a console's lines, and not quite its time

*Measured, 2026-12-07, unsettled.* Project Tabula's `experiments/2026-12-07/screen/modes.c`
set each display Sony's kernel offers on the SCPH-30001 and counted lines, time and FIELD.
The emulator under BIOS 1.60 gives the same lines and the same FIELD for all seven (NTSC,
PAL, PAL not interlaced at 628 lines, 480p, 1080i, 720p, VGA), so the rule that parts 240p
from 480p, which had been untested, holds. The time differs:

| Display | Console, cycles in two fields | Emulator |
|---|---|---|
| NTSC | 9,840,162 | 9,840,602 |
| PAL | 11,796,336 | 11,796,228 |
| PAL, not interlaced | 11,852,956 | 11,852,925 |
| 480p | 9,840,188 | 9,840,784 |
| 1080i | 9,830,272 (60.00 fields a second) | 9,840,509 (59.94) |
| 720p | 9,830,320 (60.00) | 9,840,452 (59.94) |
| VGA 640 × 480 at 60 Hz | 9,786,540 (60.27) | 9,840,656 (59.94) |

The console's times are the GS's clock's: 13.5 MHz × LC / RC, halved by T1248, from SMODE1,
and a line of as many ticks as SYNCH1's and SYNCH2's fields add up to. NTSC's is 3432 ticks
of 54 MHz, 9371.65 bus cycles, where the emulator has 9372: that's the alarm probe's 187
against 188. The emulator gives every display that isn't PAL's NTSC's frame.

A scaler on the console's component cable measured the same, and the lines' lengths in the
clock's ticks: 3432 for NTSC (1716 of its 27 MHz samples) and 3456 for PAL, 2200 for 1080i
and 1650 for 720p at 74.25 MHz, and 31.64 kHz for the VGA display.

**Not changed:** taking a line's time from the registers would be the one rule for all of
these, but it moves NTSC's line by a part in 22,000, and with it every recorded scene.
That's a batch of its own (docs/plan.md).

## A display that isn't interlaced runs a line longer, with FIELD held at 1

*Measured, 2026-12-07.* Project Tabula's `probes/display.c` counted lines and read FIELD after
SetGsCrt on the SCPH-30001. The emulator had every NTSC frame take 525 lines' time, however
many lines SYNCV summed to, and turned FIELD over at every field. The console's 526-line
display took a line longer, and its FIELD read 1 throughout. `video_timing` keeps a line's
length now, and the video clock holds FIELD at 1 when SMODE2 isn't interlaced. A game at 240p
therefore runs at 59.83 fields a second where it had 59.94.

## A scratchpad TLB entry reads back as cached, and the cache field holds three values

*Measured, 2026-12-07.* Project Tabula's `probes/tlb.c` read the kernel's TLB on the SCPH-30001
and the scratchpad's entry came back with a cache field of 3, where the emulator, going by the
EE manual's sentence that such an entry reads back as uncached, gave 2. That didn't say what
the kernel had written, so `probes/tlbwrite.c` wrote a spare entry with each of the eight
fields, with the scratchpad's bit and without, and read it back: with the bit, always 3;
without, 3 and 7 as written and every other value 2. `write_ee_tlb` does that now. The second
half matters to a program that writes a field of 0, as PS2SDK's own table does: its pages are
uncached, where the emulator had them cached.

## The `host:` device only knew addresses as Sony's modules pass them

*Observed, 2026-12-12.* `host:` is answered where a module calls IOMAN through an import, and
the name and the memory to read into were taken from the registers as bus addresses. That
holds for Sony's modules, which pass kuseg addresses. Project Tabula's IOP core runs in kseg0
and passes those, so its first open of a `host:` file found no name at all and was left to
the core, which has no such device. The addresses are made physical now, as the IOP's own
loads and stores are, and a test opens and reads by kseg0 and kseg1 addresses.

## A record made under a loader shows the loader

*Observed, 2026-12-12.* Project Tabula's record of the kernel's TLB, made on the SCPH-30001
under ps2mcp, has the GS's first page of registers, 0x12000000, not valid, where BIOS 1.60 in
the emulator has it valid. It read as a difference between two BIOS versions until the
console's own BIOS, 1.10, was read out and run here with no loader: its entry is 1.60's.
The entry in the record is ps2mcp's stub's, which takes the exception each write raises, does
the write and keeps the value, so that it can say what the display was set to. On the
console a write there took 110 ticks of the bus clock against 37 for the page after.

Two things follow. The console's BIOS is in `bios/` beside 1.60's now, kept out of git as
that is, and a probe's record can be held beside the same probe run under it with no loader.
And 37 ticks for a write to CSR, in a loop of a store, a count and a branch, is far more
than the emulator's one: unlooked-into, and noted in [plan.md](plan.md).

## The link to the IOP passes a tag and its data sent apart, and a console doesn't

*Observed on the console, 2026-12-13,* from Project Tabula's kernel. A piece for the IOP
crosses SIF1 as a quadword holding the IOP's tag and then the data. Sony's kernel sends
both by one tag of the EE's channel, from a buffer of its own. Tabula's sent the quadword by
one tag and the data by the next, which this emulator passed with Sony's IOP and the
SCPH-30001 didn't: the IOP's buffer held the last quadword of the packet before, four
times, where four quadwords of data should have been, and its channel took the real data
for a tag.

*Inferred, not measured:* the IOP's channel takes its data once it has the tag, whether the
EE has sent it or not, and reads what the link last held. The model here makes the IOP
wait for each quadword (`IopDmac::run_sif1`), so software that leaves the gap works here
and not on a console. No game is known to; a probe of the gap would need an own transfer
made around the kernel, which hasn't been written.

## Three things a console showed Project Tabula's kernel that this emulator doesn't

*Observed on the SCPH-30001, 2026-12-13,* from Project Tabula's start-state probes
(its `docs/start-state.md` and `docs/discoveries.md`). None is measured here by a probe of
this project's yet.

- **A reset of a VIF leaves VIF0's ITOP and VIF1's TOP** as they were: they read 8 and 514
  one time, 0 and 2 another, after FBRST's reset bit. Here both read 0 after it.
- **The GIF channel's control, D2_CHCR, reads 1 after 0 is written to it,** with the
  channel stopped. Here it reads 0.
- **There is no data cache here,** so a buffer that a program writes by its uncached
  address and that shares a 64-byte line with data written through the cache works here
  and is overwritten on a console when the line is written back. Tabula's kernel had that
  fault and passed every suite here.

## The IOP console capture takes a write to any file for the console's

*Seen here, 2026-12-13,* from Project Tabula's watch of a module's own device under BIOS
1.10 (its `docs/iop/devices.md`). `capture_iop_console` catches three addresses in the
BIOS's code and logs what's passed there. A module's `write` of ten bytes to a file on a
device of its own was logged as console output, ten zero bytes with no line end, and the
module's next printed line was joined to them. A line the device's own write function
printed was lost as well.

So at least one of the three addresses is passed by every write on the IOP, not only the
console's. Which one, and whether the file's number can tell them apart there, hasn't been
looked at. Until it has, a test that writes to a file on the IOP under Sony's BIOS should
write no bytes, or expect them on the console.

## The IOP console capture goes silent when a module of another size is in the boot list

*Observed, 2026-12-13, with Project Tabula's interrupt manager standing in for Sony's
inside BIOS 1.10.* The IOP was restarted with an image whose INTRMAN was 0x700 bytes
bigger than Sony's. Every module after it loaded 0x700 higher, the tty driver's write
among them, and none of the capture's three fixed addresses was passed again: no line of
Sony's own modules showed, nor of a test module's `printf`, nor of the EE's, which goes
through the IOP. The IOP itself ran as ever, which the link's traffic showed
(`--watch-sif`) and a control run confirmed.

It's the case an earlier entry here warns of, met for real: silence from the capture says nothing
about the IOP. A test that changes the boot list's modules prints through the two console
ports instead, `--iop-console-port` for the IOP and the EE's own at 0x1000F180, as Tabula's
`scripts/module-test --over` now does. Finding the driver's write wherever it's loaded
hasn't been tried.

## A disc outside the census shows no picture under Sony's own BIOS

*Observed, 2026-12-14.* The Final Fantasy XII demo (SLUS-29171), the one disc here that
isn't among the census's ten, was run for three emulated minutes under BIOS 1.60 with the
software GS. After the browser's own pictures it shows none: 276 new pictures by 72 s and
276 by 192 s. It reads nine files and no more, its sound module the last, and goes on
making the same remote calls, the pad's among them, with the EE busy 95% of the time at
one place in its program. Project Tabula's BIOS gives the same files, the same servers
bound and the same calls in the same proportions, so it's the emulator's and not a
BIOS's.

Not looked into: what the program is waiting for. It sends the IPU a few commands and
starts one transfer to VIF1 through the MFIFO, neither of which a census game leans on at
its start.

## A later BIOS asks the drive two things this one's drive doesn't know, and waits for ever

*Observed, 2026-12-16.* The European BIOS 2.00, a slim console's (ROMVER 0200EC20040614),
shows no picture here: nothing drawn in 30 s. Its first program is loaded and the IOP is
restarted as under 1.60, and then the EE asks the drive's S command 0x36 through the
IOP's server, 28,000 times in eight seconds and for as long as it's left. The drive here
answers a command it doesn't know with one byte of 0, and the BIOS asks again.

**Shown by answering it,** in a build that wasn't kept, with bytes given from outside:

| S 0x36 answered with | S 0x22 answered with | What came |
|---|---|---|
| 1 byte, as now | | 0x36 asked for ever |
| 15 bytes of 0 | 1 byte, as now | It goes on: the pad, the cards, `XDEV9`, the ROM's fonts and sounds. Then nothing: 0x22 is the next it doesn't know |
| 15 bytes of 0 | 9, 11 or 12 bytes of 0 | No picture |
| 15 bytes of 0 | 10 bytes of 0 | The first screen at 12 s, Browser and System Configuration, as 1.60's |

With both answered and the European Tekken Tag Tournament demo in the drive it starts the
disc's program, which reads its modules as under 1.60. Two more commands it doesn't know
are asked on the way, 0x1E and 0x24, and one byte of 0 does for those.

**So it's the lengths that matter, not what's in them:** the BIOS takes zeros. What the
two commands are isn't shown by this. 0x36 comes before anything else is set up and 15
bytes is the length public headers give for a read of the console's region; the image's
own settings file has a region's text at 0x180 where 1.60's has none. 0x22 is asked once
the sound is up.

**Answered with zeros at first, as a fit,** and with that the European 2.00 showed its
screens, started a disc and kept its play history.

**Then measured, 2026-12-17, on a second console:** a SCPH-70011, an American slim, whose
ROM reads `0200AC20040614`, the same version and date as the European image here. Each
command was sent through the drive's three registers from the IOP's side with ps2mcp's
reads and writes of memory, and 0x03 the same way first, which gave the `01 06 00 00`
ps2mcp had read for itself: drive controller 1.6.0.

| S command | Answer on the SCPH-70011 | Here now |
|---|---|---|
| 0x36 | 15 bytes: `00 02 00`, then `AAengAU`, then `00 00 00 ff 00` | the same under that console's BIOS; 15 zeros under any other |
| 0x22 | 10 bytes: `00 00 ff ff ff ff ff ff ff ff` | the same |
| 0x1E | 5 bytes of 0 | the same |
| 0x24 | not sent: it looks to be a switch, not a read | unknown, one byte of 0 |

**0x36 is the console's region.** The text is that console's own: the European slim's
settings file that came with its image has `EEengEE` in the same shape at 0x180. So the
lengths the BIOS insisted on are the real ones. What the second byte, 2, is isn't known
from one console. The drive here answers zeros to it, which the BIOS takes, unless the
BIOS it's given is that console's own (`0200AC20040614`), when it gives the bytes
measured: an American's text given to a European BIOS would be a wrong answer where
zeros are none. The drive here still says it's version 3.6, which is neither console's:
the SCPH-30001 says 1.2.4.

**That console's ROM was read too,** 4 MB from 0xBFC00000 with ps2mcp, twice with the same
bytes (MD5 d333558c…5f37b7); the console has no modchip. It isn't kept in the repository.
Set against the European 2.00 image, the same 95 files are in the same order and all but
seven are the same byte for byte: the directory, its extra information, `ROMVER`, `VERSTR`,
`EELOADCNF`, `OSDCNF` and `PS1DRV` differ. **The first program is one of the same:** one
`OSDSYS` serves both regions, which is why it has to ask the drive which it's in. Under
it the emulator shows the first screen at 640x448, where the European image's is 640x512,
and it opens `PS1VERA` where the European opens `PS1VERE`.

**The measured region changed nothing that was looked at.** Under that console's BIOS,
with zeros and then with its own 15 bytes: the first screen is the same picture to the
pixel at 24 s; Version Information reads the same; and with an American disc it starts the disc's program and
keeps its history in `BADATA-SYSTEM`. So this BIOS takes its region from its ROM where it
can, and what it uses the drive's answer for wasn't found.

**The model's name is given the same way now.** Version Information said Console
"Unknown", since the drive here answered the name's command, S 0x17, with zeros. Both
consoles' drives give it alike: a byte of 0 and eight of the name, for the half asked by
its offset, 0 or 8, the name's 16 bytes filled out with zeros (`SCPH-30001`, and on
2026-12-17 `SCPH-70011`). The drive here gives the name of the console a BIOS was read
from, for those two, and zeros under any other; under the SCPH-70011's BIOS the screen
now reads Console SCPH-70011.

BIOS 1.10, which also doesn't reach a disc here, is the next entry.

## The BIOS 1.10 image here stops at once, on code that isn't in the later images

*Observed, 2026-12-16.* BIOS 1.10 (ROMGEN 2000-0727) shows no picture here with no disc,
and never starts a disc's program. It gets as far as 1.60 does up to the first program:
the kernel comes up, the IOP's modules load, `rom0:OSDSYS` is loaded and started. The
first program then unpacks itself, 9.3 million instructions with three kernel calls and
no device touched, and goes into a loop it never leaves. Nothing is asked of the IOP.

**The loop sends a command to an address inside the ROM and waits for an answer there.**
It writes seven bytes to 0x1FC001AD, one at a time: two that look like a start, four of
a command, and their sum. Then it reads the same address and goes round again unless the
top four bits read are zero. The ROM's byte there is 0xFF in every image here, so it goes
round for ever. Nothing decides whether to do this: it's the first thing the program does
once it's unpacked.

**The later images have empty functions where this code is.** The start of the first
program is the same piece in 1.10, 1.60 and the European 2.00: the same unpacker in the
same places, and a call to the same address before the unpacked program is entered. In
1.60 and 2.00 the 210 words from that address are 52 functions that return at once. In
this 1.10 image they hold the code that talks to the ROM's address.

**So this image likely isn't only Sony's.** A program that waits on an answer from an
address in its own ROM would stop on any console where nothing answers, and something
that sits on the ROM's lines is the only thing that could. The console this image
belongs with has a modchip, a Crystal Chip, and its checksum (MD5 f40bccfb…fd25) isn't one a search
finds. The likeliest reading is that the image was read with the chip in place and
holds the chip's code in those slots. It isn't shown: there's no other 1.10 image here
to compare, and Sony's own 1.10 may have had something there that later ones dropped.

**Tried:** a copy of the image with that one byte read as zero gets past the loop, sends
the command once, and then stops in the kernel with nothing drawn. So whatever answers is
expected to do more than answer. The copy wasn't kept.

**Shown, 2026-12-17, by a second 1.10 image** (`ps2-0110a-20000727.bin`, MD5
a20c97c0…7caf36, the same `ROMVER`). It has the 52 empty functions, and under it the
emulator shows the first screen, reads Console SCPH-30001 on Version Information, starts
a disc's program at 12.2 s and keeps a play history in `BADATA-SYSTEM`. So the code was
the chip's, a Crystal Chip's, read along with the ROM.

**What the chip had changed, all of it:** 686 bytes in six places, every file's name and
size the same.

| File of the ROM | Where | Bytes |
|---|---|---|
| `OSDSYS` | from 0x234 of the file, which is 0x1001B4 once loaded: the empty functions | 836 in the stretch |
| `CDVDMAN` | 0x43DC | 28 |
| `XCDVDMAN` | 0x6AC8 | 28 |
| `SECRMAN` | 0x260 | 4 |
| `MODLOAD` | 0xDD0 | 1 |
| `UDNL` | 0x1F8 | 1 |

So it isn't only the first program: the drive's two modules, the security module, the
module loader and the IOP's updater each carry a change of the chip's. What the changes
do wasn't looked into.

**What it means for what's been watched under 1.10.** Runs with `--elf` never enter the
first program, and what they showed of the kernel and the IOP's modules agreed with 1.60
wherever both were run, so those stand, with one caution since: the image they ran had the
chip's bytes in `CDVDMAN`, `XCDVDMAN`, `SECRMAN` and `MODLOAD`, so a record made under it
that leans on the drive's modules or the security module is the chip's console's, not
Sony's alone. The second image is the one to run from here on.

## A file trigger hears every read of a file, so one for a video that's playing fires by chance

*Observed, 2026-12-17.* Sega Genesis Collection's steps stopped reaching the game when a
BIOS took one field longer to start it. The step at fault was
`cross after file:0VIDEOS/OTHER/ATTRACT.PSS +3.754`, which follows a press that skips the
attract video to the title.

A `file:` trigger fires on any read of the file that comes after the step before, not only
its first. The attract video starts 1.3 s after the logo is skipped, before the press
that skips it, at 1.7 s. So what the step heard was the video's next piece being read, if
one happened to be read between the press and the video stopping. Swept over the press's
wait, from 1.7 to 4 s, three waits in ten missed under one BIOS and two under another,
with no order to them. When it missed, the title waited nine seconds, played the video
again, and the rest of the steps landed in the wrong places.

The step now waits for `0B/SEGA_FFE.SR`, which the press makes the game read once on its
way to the title, 1.92 s after; its delay keeps the press 3.75 s after the one before, as
it was. Every wait swept then reached the game under both.

For a recipe: wait on a file the step before causes to be read, never one that may already
be streaming.

The Green Hill scene's recorded frame went with it. Its kept state had been made when the
video's read fell wherever it fell that day, and a state made again from the old steps no
longer gave the recorded frame either. With the new step the scene comes out the same
from one freshly made state to the next, and its frame is recorded again.

## Sony's first program sets the drive's clock in Japan's time, with the month's top bit set

*Observed, 2026-12-17,* under the American BIOS 1.60, once the drive's clock here took a
set. Until then S command 0x09 answered 0 and changed nothing, and the clock had months of
28 days.

Clock Adjustment sends seven bytes, the seven a read (0x08) gives after its first, in the
same order: seconds, minutes, hours, a zero, the day, the month and the year, in decimal
digits. **The month came with 0x80 added:** 0x82 for February, 0x92 for December. A read
here gives the month without it; what a console's drive gives back wasn't asked.

**The clock is kept in Japan's time.** With the settings' time zone at 4 hours 30 past
Greenwich, a screen set to 2002/01/31 19:30:00 sent midnight on 1 February: the time
shown, less the zone, plus nine hours. The seconds sent were zero whatever they'd been.

The clock now starts at 2002-01-01 00:00:00 as before, keeps a real calendar from 2000 to
2099, and goes on counting from a set. A set isn't in a saved state: a state saved after
one comes back with the clock unset.

