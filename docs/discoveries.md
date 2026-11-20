# Discoveries

Things that surprised us while building this emulator, kept as a companion to
the Sony manuals and [ps2tek](https://psi-rockin.github.io/ps2tek/). Newest
entries go at the end of each section.

Each entry says how it's supported:

- **Observed:** seen in a trace, in the BIOS image, or on screen.
- **Manual:** stated in a Sony manual.
- **ps2tek:** stated there.
- **Recalled:** from memory of how other emulators behave, so it's the weakest
  evidence and needs confirming.

Nothing here has been checked on a real console yet. A behaviour that "works"
only shows that the emulator and the BIOS agree with each other.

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
to diagnose.

### The BIOS measures the CPU clock against H-blanks

*Observed, ps2tek.* Boot spins reading `T0_COUNT` tens of thousands of times,
and later reports `cpuclk:295Mhz detected`. ps2tek says SCPH-39001 counts
H-blanks with an EE timer, where SCPH-10000 uses `COP0.Count`. When our run
first printed that number, H-blank was only a fixed estimate, so this check
depends on timer clocks and guest time agreeing, and on the line rate.

### `InitRDRAM`'s failure had nothing to do with RDRAM

*Observed, ps2tek.* The obvious suspect was the memory controller registers. An
instruction trace showed the `-14` came from a lookup: the BIOS reads
`D_ENABLER` at `0x1000F520`, and searches a table at `0x9FC43C80` for that
value. Reading zero finds nothing. The table lists values such as `0x1201` and
`0x2000`, and looks like chip revision data. ps2tek notes that SCPH-39001
expects `0x1201`, so a DMAC register doubles as a hardware identification.

### Failure in early boot is a tight loop on purpose

*Observed.* After the init routine returns a negative value, the boot code
branches to `0xBFC00928`, which jumps to itself. A run that "keeps going" for a
billion cycles without a fault can be parked there from the first hundred
million. **Lesson:** check where the time went, not only that nothing crashed.

### The kernel waits on an undocumented block

*Observed, Recalled.* The kernel writes `0x1A000006`, `0x1A000002`,
`0x1A000010` and `0x1A000000`, then loops until `0x1A000006` reads nonzero. The
address isn't in ps2tek. Cycling the value through 0, 1 and 2 satisfies it,
which matches our memory of PCSX2, but nobody here knows what this block is.

### The kernel needs the vector units before the IOP

*Observed.* It reads IOP RAM early, so we expected the IOP to be its first hard
dependency. Those reads tolerate zeros. The first real stop was in
`Initialize VU1`, on COP2 instructions.

### The kernel clears VU1 through VU0

*Observed, Manual.* In `Initialize VU1`, the kernel loads `VI1` with `0x421` and
runs `VISWR` in macro mode. VU addresses count quadwords, so that's byte
`0x4210`, far past VU0's 4 KB memory. VU0's data space has a window onto VU1's
registers at `0x4000`–`0x43FF`, and `0x4210` is VU1's `VI01`. So one vector unit
is resetting the other's registers with ordinary store instructions.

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

### The BIOS runs on a stack in the scratchpad

*Observed.* The kernel maps the scratchpad with TLB entry 0, then uses
`0x70003FF0` as its stack before RAM is initialised. A CPU needs somewhere to
put a stack before its main memory works, and the 16 KB scratchpad is it.

### Reset state makes bare-metal programs simple

*Manual.* `kuseg` is unmapped while `Status.ERL` is set, and that's the reset
state. A program can run from `0x00100000` with an empty TLB. Clearing `ERL`
without a mapping makes that same code fault, so test programs that need
handlers move to `kseg1` first.

## EE core

### An untaken branch still has a delay slot

*Manual.* It's tempting to detect delay slots by comparing `next_pc` with
`pc + 4`. That fails twice: an untaken branch still has a delay slot, and a
branch can target the very next instruction. An exception in either must set
`Cause.BD` and restart at the branch, so the state needs an explicit flag.

### `MULT` is a three-operand instruction

*Manual.* On the R5900, `MULT rd, rs, rt` also writes `rd`, unlike standard MIPS.
Pipeline 1 versions such as `MULT1` and `DIV1` use the upper halves of `HI` and
`LO`.

### `LQ` and `SQ` can't be misaligned

*Manual.* They clear the low four address bits instead of raising an address
error.

### `PABSH` and `PABSW` saturate

*Manual.* The manual says the result is "truncated", but its values show
`0x8000` becoming `0x7FFF`. Neither it nor the word form wraps.

### `PDIVBW` has a 16-bit remainder

*Manual.* It divides four words by one signed halfword, and each remainder is
sign-extended from 16 bits.

### The scratchpad's TLB entry breaks the page rules

*Manual.* An `S`-bit entry has a `MASK` of zero, which normally means a 4 KB
pair of pages, yet it covers 16 KB. Its match has to ignore the usual mask.

### `INT0` and `INT1` are swapped in the manual

*Manual vs ps2tek.* The EE Core User's Manual's `Cause` table puts `Int[0]` on
`IP[3]` and `Int[1]` on `IP[2]`. ps2tek's `Status` table has INT0 (INTC) on bit
10 and INT1 (DMAC) on bit 11. We follow ps2tek.

*Measured.* On a PS2, with interrupts off and an INTC request pending, Cause's
IP2, bit 10, rises: INT0 is IP2, as ps2tek says (`scripts/ee-probe`). A VBLANK
handler can't show it, since the kernel clears the request before calling one.

### Small slips in the manuals

*Observed in the Manual.* These are worth knowing about when reading closely:

- `LW`'s restriction says "halfword alignment", though it means word alignment.
- `C.LE.S`'s description repeats the wording for "less than".
- `Status.BEM` is "undefined" in the register table, but `0` in the Reset
  exception section.
- The Reset section is the better guide to reset values.

## Floating point

### An exponent of 255 is an ordinary number

*Manual.* There's no NaN or infinity, and `Fmax` is `0x7FFFFFFF`. An
"infinity" bit pattern just multiplies like any other value.

### Except in `MADD`

*Manual.* The `MADD` family's pseudo-code treats an exponent of `0xFF` as an
overflow state, including in the accumulator on entry. That instruction family
has different rules from the rest of the FPU.

### `DIV.S` clamps without setting `O` or `U`

*Manual.* Its operation only lists the `I` and `D` flags.

### The FPU isn't quite "no guard bits"

*Manual, Recalled.* The manual says guard, round and sticky bits aren't used in
rounding. Our memory of PCSX2 is that alignment still keeps one guard bit, so we
do too. This remains unconfirmed.

### VU instructions use one encoding in two worlds

*Observed, assembler.* A macro instruction's low 11 bits match the microprogram
form of the same upper instruction, so one implementation can serve both.

### `OPMULA` and `OPMSUB` swap their operands

*Manual.* The cross product idiom is `OPMULA ACC, a, b` followed by
`OPMSUB r, b, a`. Using the same order in both gives zero.

### `MADD`'s multiply has its own flag path

*Manual.* In a VU `MADD`, the result of the addition sets the status and MAC
flags, while the multiply inside it only reaches the sticky flags.

## GS and video

### Pixel storage tables are the specification

*Manual.* Chapter 8's block, column and word tables translate almost directly
into code. The same few tables cover all 13 formats, once you see that 8-bit and
4-bit formats alternate a rotated word table by row and column. The Z formats
only differ by XORing the block number with 24.

### `Q` affects `UV` textures

*Manual.* With `LCM = 0`, LOD comes from `Q` even when coordinates are `UV`. Our
`draw` program left `Q` at zero, so `log2(1/Q)` selected the minification filter
as soon as mipmaps existed. A frame hash caught it.

### A sprite can overwrite its own texture

*Observed.* A textured sprite came out flat red with a gradient along the top.
The texture sat where the Z buffer was, so drawing replaced the texture's texels
with depth values as it went. The emulator was right, and our program was wrong.

## IOP and SIF

### The BIOS boots a browser across two CPUs before any graphics

*Observed.* With the DMA and interrupt path in place, the EE asks the IOP over
SIF to load `rom0:OSDSYS`. The IOP reads the ELF out of ROM and reports
`start address 0x100008`, and then it reboots itself. All of that happens before
anything is drawn.

### One missing reset value stopped the whole handshake

*Inferred.* The first SIF1 packet arrived and channel 10 finished, but no DMA
interrupt followed, because `DMACINTEN` bit 0 gates every channel interrupt and
the BIOS never writes it. ps2tek gives no reset value. Starting it at 1 let the
boot continue through two kernel restarts, so 1 is inferred from behaviour.

### Interrupts expose the load delay

*Reasoned, not observed failing.* An interrupt between a load and its delay slot
must let the load land first. Otherwise the handler saves the stale register and
restores it on return, losing the load.

### The IOP's console is a list of addresses

*Observed.* The IOP has no console device, so ps2tek's method watches for the
print routines' addresses. It works on this BIOS, but other code lands on those
addresses after the reboot with nonsense sizes, which needs a guard. One garbled
line in the output shows the capture isn't perfect.

### EE addresses `0x1F80xxxx` are still dropped

*Observed.* The EE touches the IOP's register page, such as `0x1F801470`, and
those accesses are currently dropped on its bus. Whether it also programs the
IOP's DMA registers there isn't settled, since the trace doesn't name the CPU.
The boot gets through regardless.

### OSDSYS only opens a pad it's told is connected

*Observed, by reading the code in RAM.* An OSDSYS thread at `0x206E00` calls
`padPortOpen` only when `padGetConnection` says a slot is connected. padman sets
that from a detection pass every 30 frames, which first asks sio2man to select the
slot. mtapman hooks that request, so multitap state decides whether a plain pad is
ever polled. A wrong multitap answer stops the pad with no error anywhere.

### SIO2's status has to be ready as soon as the start bit is set

*Observed.* `SIO2MAN` writes `CTRL` with bit 0, then reads `RECV1`, `RECV2` and
`RECV3` straight away, and handles the interrupt afterwards. With the status
delivered at the end of a transfer, it read zero, which means "everything
answered". mtapman then believed in a multitap with zero slots, and slot 0 failed
on every port, so a plain pad was never polled. Results are now computed on the
start write, and only the interrupt is delayed. Whether real hardware is this fast
isn't known, only that this BIOS depends on the status being there.

### `RECV1` has a bit for each command

*Inferred from mtapman.* It tests bit 16 + n to see whether command n got an
answer, and padman sends both ports in one transfer, so one value for the whole
transfer lets an empty port hide the pad. Only `0x1100` and `0x1D100` are
documented, so `0x2D100` for command 1 is derived. Keeping `RECV1` across a reset
is also inferred.

### First-run setup needs no memory card

*Observed.* From a cold boot, five Cross presses go through the language screen,
User Preferences and a settings message to the main menu, with memory cards
reported absent. The settings go through CDVD S command `0x42`, and with them saved
by `--config`, a boot reaches the menu with no presses.

### The console's settings fit in one checksummed block

*Observed.* After first-run setup, one 16-byte block is non-zero: area 1, block 1,
`30 21 81 0E`, zeros, and a last byte of `E0`, which is the sum of the others. The
area and block parameters are my reading of what OSDSYS sends, not documented.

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

*Observed.* A linked import stub is `j function` with `li $0, n` in its delay slot.
Writing to `$0` does nothing, so that instruction appears nowhere else in practice,
and the module's name sits in a header just before the stubs. Catching it finds
every call between modules with no addresses, and it survives IOP reboots. It costs
nothing on other instructions. This is how `host:` is served.

### Retail BIOSes have no `host:` device

*Observed.* gsKit's samples expect a debug station's `host:` device, which a retail
BIOS doesn't have, so they stayed black rather than failing visibly. The files they
want, such as `bigtex.bmp`, `fhdbg.jpg` and `dejavu.bmp`, come from gsKit itself.

### Reading the guest's own code beat guessing

*Observed.* Four theories about the pad were wrong, including a blocked thread, an
EE-side wait and a CDVD fault. Dumping RAM, profiling per instruction and
disassembling padman and mtapman found the real path, and the register log settled
it in one run.

### Answering `0x1A` didn't change the boot

*Tried.* CDVD S commands `0x17` and `0x1A` now return nine zeros and a 1, which is
my memory of `sceCdReadModel` and `sceCdBootCertify`. Frames are unchanged.

### A start bit outranks the reset bits in `SIO2_CTRL`

*Observed.* `SIO2MAN` keeps `0x3BC` in `CTRL` and starts a transfer with `0x3BD`,
so bits 2 and 3 are set on the start write as well. Treating those as a reset threw
away the bytes DMA had just queued, so every controller command arrived empty and
OSDSYS never saw a pad. The language screen looked fine throughout. With the fix,
memory card and multitap probes run, and a multitap query repeats about every 37
million cycles, but no pad command has been sent yet.

### A disconnected peripheral still has to answer

*Observed.* After `rmreset start`, the IOP sends one SIO2 command to the infrared
port and spins on `RECV1` forever if it stays zero. Reporting ps2tek's
disconnected value, `0x1D100`, lets the browser's modules load, so having nothing
plugged in isn't the same as having no hardware.

### CDVD's S status inverts "no data"

*Observed.* The IOP drains old results until bit 6 of `0x1F402017` is set, and
that bit means *no* data. An unmapped register reads as zero, which says data is
always waiting, so the IOP looped on it indefinitely.

### Giving DMA channels no peer a way to finish

*Decision.* Channels for the SPU, SIO2 and others now finish after the time their
`BCR` implies, without moving data. OSDSYS's SPU driver still prints
`SPU:T/O [wait (SPU2_STATX_DREQ)]`, so this only keeps the boot moving. The SPU's
registers now exist, with bit 7 of its status always set, and the timeouts drop
to a handful. Nothing behind them plays sound.

### The browser's first drawing request is VIF1

*Observed.* With the SPU registers in place, a long boot starts DMA channel 1
after probing `rom1:DVDID`. That's the first time OSDSYS has asked for graphics
hardware, and it goes through the vector path rather than straight to the GIF.

### SIF details taken from memory of other emulators

*Unverified.* ps2tek doesn't cover these, so they come from memory of PCSX2 and
DobieStation, and the boot only shows they are good enough: sizes rounding up to
quadwords, either top tag bit ending a transfer, the EE tag sitting in the first
two words of a quadword, and the FIFO depth of 8 quadwords.

## Vector path

### Upper and lower instructions don't happen in order

*From the manual.* A VU pair runs in parallel: each side reads registers from
before the pair, and when both write one register, the upper result wins. An
interpreter has to fake that. Lower float results are held back until the upper
instruction has finished, and Q is put back for the upper one beside a `DIV`.

### No pipeline model yet

*Decision.* Every pair takes one cycle and results arrive immediately. Hardware
interlocks mean most programs can't tell, but one that reads a register during
its stale window, or depends on flag timing, will get the wrong answer. The EFU
uses host floats rather than the manual's series, so it isn't bit-exact either.

### A VIF tag can carry VIFcodes

*From the manual.* With `TTE` set, the upper half of a DMA tag travels down the
channel, so two VIFcodes fit inside the tag itself.

### VIF, GIF and the FIFOs share a page

*Observed.* The registers for the GIF, VIF0 and VIF1 all sit in the same 4 KB
page. The BIOS's "unknown GIF register" warnings were VIF registers all along.

### The first picture was the language screen, shown twice

*Observed.* OSDSYS's first frame through the vector path was the first-run
language screen, with two copies stacked. The second copy was the other double
buffer: in interlaced FRAME mode, each buffer line fills two lines of the woven
picture, so reading 448 lines ran on into the next page.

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

*Observed.* gsKit's `hires` and `coverflow` samples sat idle forever. `CSR.HSINT` had been
set since long before anything cared, and they unmasked it in `IMR` and waited. Raising
the interrupt only when a flag was newly set meant unmasking did nothing, and the handler
that clears the flag never ran. The line now follows `CSR & ~IMR`.

### Video timing lives in `SYNCV`

*Observed.* Adding up `SYNCV`'s six fields gives a frame's length in lines: 525 for NTSC,
750 for 720p and 1125 for 1080i. `hires` waits for line 405 of a field, which fixed NTSC
timing never reaches. The field layout comes from PCSX2 by memory, and the totals are the
evidence for it. Separating 240p from 480p by `SMODE1`'s divider is inference, not yet
run against either mode, and PAL's 625 lines are untested too.

### Reading byte 1 of `CSR`

*Observed.* gsKit reads the field flag with `lbu` at `0x12001001`, so GS registers have
to answer byte reads away from their base address.

### High resolution by racing the beam

*Observed.* gsKit's `hires` writes `DISPFB` once, then redraws slices of the buffer from
h-sync interrupts while it is being scanned out, in three passes at lines 0, 192 and 384.
Each line is only correct when the beam reaches it, so no single moment of VRAM holds the
picture. Composing a frame at one instant shows bands of stale drawing, so frames are now
built line by line as the beam passes.

The start of the picture matters too. gsKit's targets count h-syncs from v-sync, and the
picture begins at `DISPLAY`'s DY rather than straight after blanking. Starting a few lines
late left one corrupt row above a pass boundary, because the next pass had already begun.

### Memory card replies were read out of the BIOS

*Observed.* What I remembered of the card protocol put the `0x2B` acknowledge at index 1.
`SECRMAN` and `MCMAN` are in ROM, and they show otherwise: a plain command ends in the
acknowledge and terminator, and one carrying data has the acknowledge ahead of the data
and an XOR checksum in its place. A reply's last byte being `0x66` means an error.
`MCMAN` changes the terminator from `0x55` to `0x5A`, and checks for it.

Each `0xF0` authentication step has its own shape: steps 1, 2, 4, 0xF, 0x11 and 0x13 send
data, 6, 7 and 0xB take data, and the rest only acknowledge.

### MagicGate is stubbed

*Inferred.* `SECRMAN` asks the mechanism to verify the card with S-commands `0x80` to
`0x8F`, and only tests the first result byte. All of them answer with zeros, so the card
sends no real data and any card passes. Software that wants a real MagicGate signature,
as opposed to `SECRMAN`'s pass, won't get one.

### The SIO2 queue stops at the first empty slot

*Observed.* `sio2man` doesn't clear the queue. Running all 16 slots reran stale commands
from longer transfers, whose missing peripherals set `RECV1`'s high bits, and `SECRMAN`
rejected the transfer even though the card had replied correctly.

### SIO2 commands have separate send and receive lengths

*Observed.* A command has a send length at bit 8 and a receive length at bit 18. Under
DMA, each command takes up a whole block in both directions: `MCMAN` uses 144-byte blocks,
so input past the send length is thrown away and replies are padded.

### A disc's key spells out its boot program

*Observed.* OSDSYS reads the disc key twice, with modes 75 and 3075, and rejects a key
whose first five bytes are zero or differ between reads. It then rebuilds a name such as
`SLUS_123.45` from the key's bits, to compare with `BOOT2` in `SYSTEM.CNF`. A disc image
has no key, but it can be worked out from that file, which is what the drive does when a
disc goes in. The program's name has to have that form, so a disc can't boot `MYGAME.ELF`.

The check of the name against `SYSTEM.CNF` is inferred from the comparison routine beside
the key check, and hasn't been tried with a mismatch.

### OSDSYS reads the disc type from the EE

*Observed.* The drive looked like it was being ignored. The warning was
`unmapped read at 0x1f40200f` on the EE's bus: OSDSYS reads that register directly, so
the drive's registers have to be mapped on both buses.

### A DVD's path table is at a fixed sector

*Observed.* On a DVD, CDVDMAN ignores the path table location in the volume descriptor
and reads sector 257. A homemade image without one there fell back to the menu, even
though the same files boot as a CD. It also reads DVDs with N command `0x06`, not `0x08`,
at least for opening files, so `0x08`'s sector header hasn't been tested against the BIOS.

### SPU2 status and the BIOS's sound drivers

*Observed.* The `SPU:T/O [wait (reset)]` messages came from answering `STATX` with bit 7
always set. Disassembling `LIBSD` and `CLEARSPU` from ROM shows three separate waits:
after enabling a core a driver wants `STATX & 0x7FF` to be zero, before a transfer it
waits for bit 10 to clear, with no timeout in one place, and in its DMA callback it waits
for bit 7 to rise.

*Decision.* `STATX` is now zero after enabling, loses bit 7 when `ATTR` picks a transfer
mode, and gains it when the DMA channel finishes. Port transfers finish at once, so bit
10 stays clear.

*Observed.* `ATTR` bit 14 unmutes, as on the PS1. Reading it as a mute bit gave a perfectly
silent run with every voice keyed on correctly, since both cores write `0xC000`.

### Halfword writes to IOP DMA registers

*Observed.* `CLEARSPU` writes `BCR`'s block size and count as two halfwords, unlike the
drivers seen so far, and the register file kept only the count. Channel 4 showed `BCR`
`0x00300000`, which read as a 12 MB transfer.

*Decision.* Channel registers now take a mask, so that a partial write merges. Global
registers ignore it, because `DICR`'s flags clear on a write of 1.

### How the BIOS's sound starts

*Observed.* The menu sound uses core 1 and `KON` on voices across both halves, and
`EVOL` on core 1 climbs slowly from zero to `0x13D2` over a second, so part of the
intended swell is its reverb.

*Observed.* The BIOS's reverb values match the shape of the PS1's presets, with `IN_COEF`
at `0x8000`, and the registers keep the PS1's order as 32-bit pairs, so the PS1's reverb
formulas apply. Sound is written ahead of a moving cursor and read back when the cursor
reaches it, so in a delay line the writer has the larger offset. Adding reverb raises the
BIOS sound's level by 5 to 20 percent, and it stays stable.

*Unknown.* Reverb runs at half rate with plain averaging, not the real filters. Voice
interpolation is linear, because the real Gaussian table isn't to hand. Nobody has yet
listened to the recording against hardware.

### The IPU's first half

*Decision.* Commands run to completion when their data is there, and otherwise stay busy
and resume as it arrives. The device draws from its input port only as it needs bits, so
DMA channel 4 stalls naturally when the FIFO is full.

*Observed.* The EE User's Manual corrected several guesses. `BDEC` reads the coded block
pattern from the stream itself, since `CTRL.CBP` is read-only. Every command interrupts as
it ends, and `TOP` reports busy during one. `CSC` truncates each product to one fraction
bit before adding, and pixels under `TH0` lose their colour as well as their alpha.

*Observed.* The manual leaves MPEG-2's code tables to the standard, so they're written
from memory. A test that they're prefix free and fill the code space found one real error
in table B-15. Table B-15 leaves gaps on purpose, so that test can only prove its shape,
and it can't catch a wrong run or level in any table.

*Observed.* The manual lists VDEC's codes with their exact results, so those tables were
generated from its text. Its motion code table repeats `00000011001`, and the second copy
is dropped. RGB16's alpha bit marks translucent pixels (`A8 == 0x40`), not opaque ones.

*Decision.* A macroblock's length isn't known in advance, so `BDEC` decodes from a copy of
the read position, and starts again with more data if it runs out. A macroblock only
commits its bits and DC predictors once it has decoded whole.

*Observed.* ps2tek says `IPU_CMD` shows the top of the stream before the first command,
and that a reset interrupts if a command is running. Both are implemented on its word.

### Checking the IPU with real software

*Observed.* FFmpeg's `mpeg12data.c`, `mathtables.c`, `idctdsp.c` and `mpegvideodata.c`
agree with every table written from memory: B-14, B-15, the DC sizes, coded block
patterns, both scans and the non-linear scale. A deliberately wrong entry was reported, so
the comparison does detect errors.

*Observed.* PS2SDK's `libmpeg` sample plays a stream from `scripts/make_test_mpeg.py`
through `VDEC`, `BDEC`, `CSC` and DMA with no changes. A separate reconstruction in Python
agrees with the emulated output to within 4 on every channel, with a mean squared error of
0.18. A predicted picture, with motion vectors, coded block patterns and non-intra blocks, then
matched the encoder's own reconstruction exactly on every pixel. B pictures haven't run.

*Observed.* The quantiser matrix is indexed by position in the scan, not by position in the
block, as PCSX2 does too. So with the alternate scan the weights land differently from what
the MPEG-2 standard implies, and a stream encoded by the standard decodes slightly off: an
error of 1.1 against 0.23 when the reference does the same. No hardware has confirmed this.

*Observed.* `libmpeg` shows a picture only when the next one arrives, so a stream's last
picture never appears. That looked like a decoder failure at first: a single-picture
stream leaves the screen black.

*Observed.* The first predicted picture hung. `libmpeg` copies blocks through DMA channel 9,
memory to scratchpad, for motion compensation, and that channel had no peer, so it stayed
busy forever. Channels 8 and 9 now work. Channel 8's destination chain mode doesn't.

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
comes from what `sifman` expects.

*Observed.* AddressSanitizer can't catch this kind of overrun, because it stays inside the
object. The IOP console capture watches fixed addresses, so its silence proves nothing:
"Update reboot complete" appeared only once tracing showed it.

### Stopping a DMA channel keeps its tag

*Observed.* The kernel's `SifSetDma` stops SIF1 by writing zero to `D6_CHCR`, then reads it back
and sets `0x184` to carry on. The manual says only `STR` can change while a channel runs, so
the tag survives. We were clearing it, which read as `REFE`, so a chain ended after its data
and before its command packet. Any EE-to-IOP transfer big enough to still be running at the
next `SifSetDma` could lose what followed. The game hung waiting for a reply to a command it
had never really sent.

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
drops that press, so resume from before it.

### A full FIFO could lose a tag's VIFcodes

*Observed.* Katamari crashed into a kernel loop soon after entering a 3D scene, with VIF1 reporting
"unknown" commands like `0x3F800000`, which is 1.0. With `TTE` on, a tag's upper half holds
VIFcodes. We updated the channel, then tried to push that half, and a full FIFO threw it away, so
the data after it ran as commands. Only heavy VIF traffic fills the FIFO that way. A tag now waits
until its half fits.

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
system checks run the BIOS menu both ways.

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
[gs-hardware.md](gs-hardware.md) records the method and everything found, written to stand on
its own for other homebrew developers.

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
the hardware falls just short.

*Surprise.* It doesn't hold for large sprites at any one precision. Put in the renderer with
24 bits below the point, it moved most of `bigtex`'s 640-pixel picture by a texel, and large
sprites measured on the console showed that's wrong: there, the exact quotient is closer. The
renderer keeps the exact quotient until the whole rule is known.

*Observed.* Triangles interpolate in blocks of 8 pixels lined up with the screen: inside a block
the GS steps by a gradient slightly short of the exact one, and each block starts again from a
more accurate value. [gs-hardware.md](gs-hardware.md) has the patterns.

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
configurations, so the test does reach it.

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
complexity with no gain, and kept as `build/patches/vif-expectations.patch`.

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

### Disc images beyond plain sectors

*Decision.* `--disc` takes an `.iso` of 2048-byte sectors, a `.bin` of raw 2352-byte ones, found by
the sync pattern at its start, or a `.cue` sheet over one or more `.bin` files, with tracks in
modes 1 and 2, audio, pregaps the files leave out, and INDEX 00 before INDEX 01. A raw sector's
data starts after its header, which says whether it's mode 1 or 2. A CD read can ask for 2328
bytes a sector, from the data on, or 2340, from the header; for an image with only the data, the
sync, header and form 1 subheader are made up around it. The system checks boot the homemade CD
as raw sectors through a cue sheet too, to the same picture and loading at the same cycle.

*Decision.* GetToc now returns a real table of contents, in PCSX2's layout, which hasn't been
checked on hardware. A CD's lists its first and last tracks and its lead-out, then each track's
type (0x41 for mode 1, 0x61 for mode 2, 0x01 for audio) and start, in BCD minutes, seconds and
frames from 00:02:00. PCSX2 puts track n at byte 10n + 30, so track 1 starts at byte 40, ten past
where the lead-out's entry ends. A DVD's is its physical format information: fixed bytes, and the
last sector of the first layer, counted from 0x30000.

*Decision.* A dual-layer DVD image holds both layers in turn. The first layer's volume
descriptor gives its size, and the second layer starts with a volume descriptor of its own, as
PCSX2 finds it. Reads from the second layer report layer 1 and number its sectors from 0x30000
again.

*Observed.* A read's sector size is in its parameters, which the drive already keeps in saved
states. They now stay until the read's seek ends, rather than a new field holding the size, so
existing states still load.

### The SPU2's voices, as the PlayStation's

*Decision.* The SPU2's voices now do what psx-spx describes for the PlayStation's SPU, which they
descend from; none of it has been checked on a PS2 yet.

- **Interpolation** is the 4-point Gaussian filter, through psx-spx's 512-entry table, weighing
  the last four samples by the top eight bits of the voice's fraction. It isn't quite unity: a
  constant 0x4000 at position 0 comes out as 16318.
- **Pitch** past 0x3FFF becomes 0x4000. With PMON, the previous voice's output, plus 0x8000, scales
  the step, with psx-spx's sign glitch for pitches past 0x7FFF. Voice 0 can't be modulated.
- **Noise** is one 16-bit shift register a core, clocked by the attributes' shift and step, and a
  voice in NON plays it in place of its samples while still stepping through them, so its end
  flags and address carry on.
- **Volume sweeps**, for voices and the master volume, step as an envelope does, from wherever the
  volume was, and a voice's current volume reads back at offsets 0xC and 0xE. Sweeps carry on
  whether the voice plays or not.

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
its opening, credits and first scene.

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
hang the GS. Those notes in `docs/gs-hardware.md` say so.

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
included, now run VU0's microprogram to its end first, as the EE would wait for it. Gran
Turismo 4's opening plays clean, and nothing else's frames changed.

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

*Decision.* Each pair counts as a cycle. DIV and SQRT's Q lands seven cycles after they issue,
and RSQRT's thirteen; the EFU's P lands 11 to 54 cycles after, by instruction, as PCSX2 tables
them from the manual. WAITQ and WAITP wait for them, as does a new division or EFU instruction.
FMAND, FMEQ, FMOR, FSAND, FSEQ, FSOR, FCAND, FCEQ, FCOR and FCGET see the flags as they were four
cycles before; FCSET and FSSET write them at once. Compiled VU code records each pair's flags as
it goes, leaves those instructions to the interpreter, and isn't used while a Q or P is on its
way. FFX's characters are whole, with the JIT and without. Other stalls aren't modelled, so code
that relies on them still runs as if there were none.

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

*Observed.* `scripts/vu-probe` runs small microprograms on the PS2 and in the emulator and
compares what they store: see [vu-hardware.md](vu-hardware.md). The latencies of Q and P, the
flags' delay of four cycles, WAITQ, and the random number generator's taps all match what the
emulator already did. Two things don't. WAITP lets go a cycle before P can be read: an EFU
instruction and WAITP take exactly its latency, not one more as the division unit's do, and a new
EFU instruction waits likewise. And data hazards stall: an arithmetic result or a loaded
quadword can be read four cycles after it's made, and whatever reads it sooner waits, which the
emulator doesn't model yet. ELENG, ESIN, EEXP and the EATANs also differ in the last bit or two.

*Decision.* WAITP and the EFU now let go a cycle sooner. Data hazards come next, with their rules
measured first.

*Then.* The rules, measured with a second suite: the stall is per field, a broadcast reads one
field, writing a register twice doesn't wait, the accumulator doesn't wait, the lower unit's
moves, loads and stores take part like the FMACs, and of the integer unit only ILW's result waits.
Both engines stall by them now. The JIT checks a read only where a stall can happen, in a block's
first three pairs or within three of a write in it, since dynamic stalls only lengthen distances,
and records a write's ready cycle only where something could read it too soon. Its random
programs needed fewer registers, and arithmetic beside a loop's last pairs, before they caught
mistakes in that. And VU1's bursts now last its own cycles in guest time, stalls included, where
they had lasted a cycle a pair. The three scenes kept their frames through all of it.

*A trap in measuring.* VPU_STAT doesn't show VU1 busy at once after CMSAR1 starts it, so a poll
that waits for VU1 to stop can find it stopped before it has begun, and read data memory while
it runs. The first results said EATAN and EEXP finished at 34 cycles, and the random numbers
went wrong after 22: those were reads of memory the program hadn't written yet.

### PRId, FCR0 and the registers no manual names, read on a PS2

*Measured* with `scripts/ee-probe`, after the BIOS and ps2link have run. PRId reads `0x2E20`,
which the emulator already used, and FCR0 the same, `0x2E20`, where the emulator had a
placeholder of `0x2E30`; it reads `0x2E20` now. The registers the BIOS writes that no manual
names read as:

| Address | Value |
|---|---|
| `0x1000F100` | `0x00000020` |
| `0x1000F110`, `0x1000F120`, `0x1000F140` | `0` |
| `0x1000F130` | `0x00000002` |
| `0x1000F150` | `0x0000001E` |
| `0x1000F400` | `0x00000004` |
| `0x1000F410` | `0x0207F090` |
| `0x1000F420` | `0x00001454` |
| `0x1000F430` | `0x00400000` |
| `0x1000F440`, `0x1000F450`, `0x1000F470` | `0` |
| `0x1000F460` | `0x00000007` |
| `0x1000F480` | `0x00001280` |
| `0x1000F490` | `0x00882222` |
| `0x1000F500` | `0x00000001` |

D_ENABLER reads `0x210C` and `0x1000F590` `0x70`. These are what the BIOS left, not what they
reset to, and what they do is still unknown; the emulator reads them as zero, which the BIOS
tolerates.

### Jak and Daxter, and how late INT0 reaches the core

*Observed.* Jak and Daxter: The Lost Frontier stopped after the PS2 logo. The SIF wasn't at
fault, whatever the IOP's state suggested: after its IOP reboot, commands and replies carried on,
the last a request to load `cdrom0:\IOP\989SND.IRX`, answered. The EE had stopped in a wait
for VBLANK start: it clears the request in I_STAT, enables interrupts, and polls I_STAT until the
request is back. VBLANK start was unmasked, so the kernel's handler took the request and cleared
it, at `0x8000040C`, before the poll could read it, every time.

*Measured* with `scripts/ee-probe`, which runs the same wait on a PS2: the poll sees the request
in 64 of 64 fields, though the handler runs each time and the request is cleared soon after. The
emulator, running the same program, saw it in 16 of 64. Clearing the request takes effect at once
and it doesn't come back, so the difference is when the core takes the interrupt. Unmasking a
pending request with a write to I_MASK, then storing COUNT until the exception, gives 12 to 74
cycles from the write to the exception, then 212 or more to the handler. So a program reads I_STAT
before the interrupt it raises arrives, and a loop polling for it sees it.

*Decision.* INT0 now reaches the EE's core 12 cycles after INTC raises it, the shortest measured,
and drops at once when the request is cleared or masked (`src/ee/ee_interrupt_delay.h`). The
probe then sees the request in 64 of 64 fields in the emulator too, Jak reaches its first
screen, and Tekken Tag Tournament's demo, which had stopped on its logo, its character select.
The scenes keep their frames.

*Then INT1.* The same two tests with the DMAC, on the scratchpad's channel 9 moving a quadword:
from unmasking a finished transfer's status in D_STAT to the exception is 3 to 5 cycles on the
console, then 795 or more to the handler, and a loop polling D_STAT for the transfer's end sees it
in 64 of 64 rounds, though the kernel's handler runs each time. The emulator took INT1 at once and
saw it in none. With INT1 rising 5 cycles after the DMAC raises it, the probe measures 4 cycles,
and sees it in 64 of 64. That INT1's way is so much shorter than INT0's while the polls behave
alike suggests the console's slow uncached loads, which the emulator doesn't time, play a part;
the delays are what make the emulator's polls come out as the console's do.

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
stream from the disc.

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
emulator then gives the probe's answer exactly.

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
XORed with the first. Decoded that way and laid out in rows, Tekken 5's American logo makes the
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
top vertex. [gs-hardware.md](gs-hardware.md) has it in full, and `scripts/gs-interpolation`
scores it, and the exact plane, against every suite the console answered.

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

*Measured.* A new probe (`scripts/ipu-probe`, [ipu-hardware.md](ipu-hardware.md)) feeds the IPU
bitstreams coded to order and compares everything each command gives. VDEC matched at once, every
code of every table. CSC didn't: a PS2 lets luma below 16 darken the colour rather than clamping
it, and cuts each product's dropped bits toward zero, which together moved about a third of
random pixels' channels by up to 19. FDEC's skips can fall 32 bits short, when they'd pass the 64
bits from the stream's 32-bit word. And BDEC's handling of what follows a macroblock was a guess:
a PS2 looks for a start code only after 8 zero bits, past zero bytes, and calls anything else
there an error, where the emulator called any 8 zeros a start code; on an error it still sends
the planes decoded before it; and an MPEG-1 DC size past 8 or an escape level of 0 is an error.
The stream has to end with a start code, or the last BDEC waits for one forever, which the first
version of the probe found by hanging. The emulator now does all of this. Its inverse DCT still
differs where large coefficients overflow inside it.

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
mantissa matched 75%.

### What VIF1 writes to the fields a vector hasn't got

*Measured.* A new probe (`scripts/vif-unpack-probe`, [vif-hardware.md](vif-hardware.md)) sends
VIF1 packets coded to order and reads VU1's memory back. Every format's elements, skipping, masks,
modes and TOPS were right. The fields a V2 or V3 vector hasn't got, which the manual leaves
undefined and the emulator wrote as 0, aren't: a V2's Z is its X and its W its Y, and a V3's W is
the next element of the data, but only when that's in the same 64 bits of the transfer as the
element before, so it comes and goes from vector to vector. The VIF seems to hold its data 64 bits
at a time. Filling, where WL is more than CL, writes the next vector's data decoded as a V2, not
the row; no game measured relies on that, so it's written down and not yet modelled.

### DMA chains, and a third CALL

*Measured.* The VIF probe can send DMA chains too, so `chains` sends every kind of tag to VIF1,
with CALL and RET nested, IRQ under TIE, and tags with no data, and reads back what arrived and
the channel's registers. All match but one: a CALL with the address stack full stops the channel
at the tag, its data unsent, where the emulator pushed a third address and carried on.

### The IPU's alternate scan, and samples past 10 bits

*Measured.* Rebuilding the IPU probe's random blocks coefficient by coefficient found two rules.
A coefficient's weight is the matrix's for its place in the block, as the standard says, not for
its place in the scan, which only differs with the alternate scan: a test stream's alternate-scan
picture had been left unchecked on the belief that the IPU differed from the standard there, and
now decodes through `libmpeg` exactly. And the inverse DCT, exact for every single coefficient,
wraps its result at 10 bits before holding it to −256..255. The first random suites had also
mixed in garbage: a macroblock starting with 8 zeros makes the one before it look for a start code
and skip to the next byte, after which both machines decode nonsense differently. Real streams
put a header between macroblocks, so the generator now avoids it.

### A probe on the IOP, and the pad measured

*Measured.* The probes so far ran on the EE. The IOP probe is an IOP module, which a small EE
program loads from `host:` after the BIOS's SIO2MAN, and which writes its answers back to `host:`;
the emulator runs the pair too, its BIOS loading the module from the emulator's `host:` service.
Its first suite talks to the pad through SIO2MAN. With port settings recalled from memory the pad
answered nothing; starting the BIOS's PADMAN and reading SIO2's registers back gave the right ones
(SEND2 is 0x00020014). Every config reply the emulator gives matched, including the VREF and motor
replies added for Gran Turismo 4 from documentation. What didn't: a pad answers only as many bytes
as its reply has, the line reading 0xFF after, and SIO2 flags a transfer that runs past them as it
does a missing device; and a config command outside config mode gets only the mode byte back.

### Reading a memory card without disturbing it

*Measured.* The IOP probe reads the console's memory card with commands that only read, keeping
none of its data. Twice the card stopped answering altogether: a transfer a byte shorter than the
reply leaves a card in the middle of a command, deaf until it's reinserted. And after reinsertion
it answered nothing at all, because a card answers only MagicGate's commands until MCMAN has
authenticated it, which the first runs had inherited from a diagnostic that started MCMAN. With
both understood, every reply matches but three the emulator had wrong: 0xFF while the command
goes out, where it gave 0, and the two terminator commands' layouts.

### A drive that wouldn't read, and how fast a real one does

*Measured.* With a disc in the console's drive, the IOP probe's reads all failed: the drive was
spinning and knew the disc, but its N status never set the ready bit, and `sceCdInit` waits for
that bit without limit, which hung the console. Neither a break nor the tray helped. It was boot
certification, S command 0x1A with the BIOS's version and region, which the browser sends at
power-on and ps2link's boot skips; after it the drive is ready until it's turned off. Then the
reads all matched the ISO by hash, and their times showed how far the emulator's flat 0.56 ms is
from a drive: at least 1.1 ms a read, seeks from 7 to 201 ms by distance, a spin up of 1.5 s, and
streaming at 8.4 to 13.3 MB/s from the inside out, but only if each read starts on a 16-sector
ECC block. One sector off, every third read waits 36 ms, and streaming falls to 2.4 MB/s, a
quarter. The first runs had started their streams at a third of the disc, ten sectors into a
block, and looked slow for no reason, until one started on a block's start.

### A drive's window, and the emulator's first disc timing

*Measured, and modelled.* Pausing between reads showed what the drive keeps: four ECC blocks
from where a read began, which a read in the window's second half moves on by two. Past it, or
back into a block already read, is a seek of 50 ms or more, even one block away. That explains
the speed of long reads: CDVDMAN breaks them into reads of 64 sectors, each as long as the
window, so each one misses, and a game's large `sceCdRead` goes at 2.4 MB/s, not the 8 to 13
of 16-sector reads in order. The emulator now times a DVD's reads by this window, the seek curve
and the radius's rate, instead of 0.54 ms each; 84 of the disc suite's 108 reads come within a
quarter of the console's. The emulated BIOS reads this DVD with the CD read command, so the
timing follows the disc, not the command. The game recipes, timed against reads of 0.54 ms,
don't survive it: Final Fantasy X's presses land on other screens. They run with
`--instant-disc` until they're timed again.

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
released keeps running silently, as on a console.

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
without AutoDMA, and rounded volumes toward zero.

### Reverb, held to a console

*Measured, and fixed.* The emulator's reverb came from the PlayStation's, and was nearly silent:
it shifted the effect volume as it does a voice's, so 0x7FFF was -2. Fed a burst through a
reverb set up path by path, a PS2 showed PCSX2's model to be close: each side at half rate on
alternate samples, through 39-tap filters, always running, with bit 7 gating only its writes.
But two samples late, until the filters took the current sample too and the right side went
first; and the crossed lines, which carry from one side to the other, came out early on one side
and late on the other until the cursor moved on between the two sides' steps. Now every path
matches within one. Along the way, reading sound RAM back twice cut the console off the network,
until the probe masked the DMA channel's interrupt it never handled.

### The GIF's packets, held to a console

*Measured.* The census said the GIF's handling of packets was the largest thing games use that
nothing had checked: every GS probe wrote its registers as A+D through PATH3, while games send
packed vertices and colours by the hundred million, through VU1's XGKICK as often as not. The
GS probe learned to send packets as they are, through any path, and four suites drew with every
packed format and descriptor, junk in their unused bits, fog and the vertex flag that holds a
kick back, REGLIST, IMAGE, NLOOP 0, sixteen registers and PRE, through PATH1, PATH2 and PATH3.
All of it matched but one: a tag's PRE sets PRIM only in PACKED mode, and a PS2 ignores it in
REGLIST, where the emulator had sent it. Two things the suites ran into belong to the GS and
are already open there: sprites' texture coordinates landing on a texel's edge, and fog across
Gouraud triangles; the suites keep clear of them.

### The depth test switched off, and a Z buffer behind a Z-format frame

*Measured, and fixed.* Next in the census came modes of the GS's that no suite drew with, among
them two that Final Fantasy X and Gran Turismo 4 use by the million: the depth test switched off
(ZTE 0), and frames in Z formats. With ZTE 0 a PS2 draws every pixel, whatever the test, but
writes no Z; the emulator wrote it. And with the frame in PSMZ24, a Z buffer in PSMZ32 isn't laid
out as PSMZ32 at all, but as PSMCT32: its Z for pixel (0, 0) lands where a colour buffer's would.
Transfers between the formats keep the usual renumbering of blocks, so it's the drawing that
lays the Z buffer out the other way from the frame. The first runs blamed both on Z's known
interpolation, until sprites, which have one Z, took that out. Gran Turismo 4's race now draws a
little differently. AA1, also in the census, differs along every edge, and stays open.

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
which only raises the interrupt (STAT's INT without VIS) and carries on, so the codes after it
run. Stalled, STAT reads VPS 2, and the FIFO's count leaves out two quadwords more than the one
being decoded. `scripts/vif-unpack-probe --only codes`; the emulator had stalled on a MARK too,
and read VPS 0 and a fuller FIFO. MSKPATH3, DIRECT, DIRECTHL and the flushes after MSCAL already
matched.

### A DVD sector's header holds a real IED and EDC

*Measured.* Read as a game's CDVDMAN reads a DVD, with N command 0x08, each 2064-byte sector
starts with ECMA-267's ID (a flags byte of 0 on a single-layer disc, then the sector number plus
0x30000), its two-byte Reed-Solomon IED, and six zero bytes of copyright management, and ends
with ECMA-267's 32-bit EDC over all of that and the data. PCSX2's layout, which the emulator had,
puts 0x20 in the flags byte and zeros in the IED and EDC. The BIOS's own CDVDMAN can't make
these reads, so `scripts/iop-probe --only dvd` drives the command itself, with the CDVD's
interrupt masked so that CDVDMAN never sees it. The same reads show streaming pausing every 64
sectors by amounts that depend on the speed byte, measured but not yet modelled.

### A DVD's table of contents ends with an EDC

*Measured.* N command 0x09's 2064 bytes for a DVD are PCSX2's layout for the first 2060, and an
ECMA-267 EDC over them in the last four, which PCSX2 and the emulator left at 0. The same suite
found a seek command takes 45 ms less than a read's seek and leaves nothing read, and a stop
leaves the drive status at 0 and costs a 1.5 s spin up after (`scripts/iop-probe --only toc`).

### The SPU2 reads a halfword a sample after NAX points at it

*Measured.* The IRQ address shows when a voice really reads sound RAM: a sample after NAX moves
to a halfword, with a block's header read along with its first halfword. A data port write
raises the IRQ at the address after it too, a DMA read only where it reads, and the reverb only
as it writes, never as it reads (`scripts/iop-probe --only irq`). Under ps2link the IOP has the
SPU2's interrupt enabled with nothing to answer it, which may be what twice cut the console off
the network: the probes now mask it.

### AutoDMA takes a block per half played, and leaves what it played

*Measured.* With AutoDMA, a core takes a block each time it finishes half its buffer, into the
half just played, and none up front; it plays from the same free-running position as without
AutoDMA, and doesn't clear what it played. The emulator had taken two blocks at once, reset the
position, and zeroed each sample played (`scripts/iop-probe --only autodma`).

### SPR-to with TTE writes the whole tag into the scratchpad

*Measured.* Chained into the scratchpad with TTE, each tag's whole quadword lands there ahead of
its data, where a VIF is given only the tag's upper half and the GIF draws as if given nothing.
Tekken Tag Tournament chains into the scratchpad with TTE, and with the tags there its character
select screen draws its portraits, characters and timer, where it had drawn empty grey panels.
The same suites found every tag of the
GIF's channel, and of SPR-to, carrying its data as the manual says, and TIE stopping after a tag
with its IRQ bit (`scripts/gif-packet-probe --only gif-chains` and `gif-scratchpad`).

### A DMA channel resumed keeps what its last tag said

*Measured.* Channel 4, stopped partway through a CNT's data and started again with CHCR's TAG
written as 0, goes on to the chain's next tag on a PS2. The emulator had taken TAG from CHCR as
written, 0 being REFE, and ended the chain. It now keeps the end from the tag it last read
(`scripts/ipu-probe --only chains`). On the IPU's channel a CALL delivers nothing at all.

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
stalls it with ER1 in STAT, CODE holding it, and nothing after it runs. The emulator had run
them (`scripts/vif-unpack-probe --only vif0`). Everything games send VIF0, chains with TTE, MPG
and the cycle and mask codes, matches.

### Texture format 0x09 is PSMCT24

*Measured.* Final Fantasy X samples textures in format 0x09, which the manual doesn't list. A PS2
samples it exactly as PSMCT24; the emulator drew nothing (`scripts/gs-probe --only
odd-textures`). The Z formats as textures read as their colour twins, as Gran Turismo 4 uses
PSMZ24. A transfer in format 0x3F, which Ōkami sends, writes nibble pairs into a corner of the
area by no rule found yet.

### VIF filling looks ahead

*Measured earlier, now modelled.* A vector the VIF fills while WL is more than CL is the data at
the next vector's start, taken as a V2 of its element size, or broadcast, or for V4-5 the next
pixel: 209 of 211 filled vectors, all V4-5's. Modelled, the fill suite went from 4 of 52 tests
matching to 50, cycles from 24 of 40 to 37, modes from 25 of 56 to 39. Two V3-32 vectors take
the element before, by no rule found.

### VIF mode 3 keeps data in the row, and V4-5 goes in halves

*Measured earlier, now modelled.* Mode 3 writes data as it is and keeps it in the row, even
where a mask protects memory. V4-5 is two halves to a mask: the row in x clears y, the row in z
clears w; offset mode leaves it alone and difference mode acts as mode 3. With filling, every
VIF test now matches but two filled vectors.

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
and the films play cleanly. How long the EE waits isn't charged to it yet.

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
for it forever, a hang.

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
far worse at first, as the reciprocal colour uses is only good to a part in a million: 40 bits.

### Z that folds under a 16-bit frame

*Observed.* Gran Turismo 4 draws a PSMCT16 frame over a PSMZ24 buffer, and the console wrote Z for
only half of each 32 by 32 square. Points whose Z named them showed the buffer is paged as the
frame is, holding half its Z: a pixel's Z goes where the usual layout keeps another pixel, x
taking bit 5 from y and y bit 4 from x, so rows 16 apart share a Z. A PSMCT16S frame doesn't
fold. Once the renderers folded Z, a probe failed only in full runs: the draw thread's bands of
8 rows raced on the shared words, as did the GPU's invocations. A PS2 takes the two rows in
order, so the draw thread now draws such a primitive whole, and the GPU draws its batch in tiles
32 rows tall, each invocation taking both rows. Drawing them on the CPU instead had cost Katamari
Damacy a third of its speed, because its batches fold too.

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
what they hold is something else.

### Antialiasing by distance

*Observed.* AA1 had been left unmodelled because the manual doesn't say how coverage is worked
out. Against the console's frame, an edge pixel's alpha was nothing like the share of the pixel
the triangle covers: pixels the triangle doesn't touch at all were drawn, with alphas up to 44 of
128. It is 128 plus 128 times the distance from the pixel's centre to the edge, measured along x
or y whichever crosses the edge more directly, to within 0.3 of a step: a fringe a pixel wide
outside every edge. Without blending that coverage is the blend; with blending it isn't used.
The one real frame with AA1, PS2SDK's cube, then still differed where faces meet, until the
fringe stopped writing Z.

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
([vif-hardware.md](vif-hardware.md)). VIF0 did too, until Katamari Damacy stopped on a loading
screen with VIF0 at the console's speed; it's left as it was, below.

*A probe setting.* The same suite's sums came out a unit in the last place apart until the
emulator ran with exact VU floats, as `vu-probe` always has; `vif-unpack-probe` now does too,
with `--fast-floats` for the host's.

### How long the EE waits for the IOP

*Measured* with `scripts/sif-probe`: the EE times round trips to a module on the IOP with Count,
64 of each, on the console and in the emulator, at its usual lookahead of 8,192 and at 512.
Medians in EE cycles:

| Round trip | PS2 | Emulator, 8,192 | Emulator, 512 |
|---|---|---|---|
| A read of SMFLG, between two reads of Count | 7 | 3 | 3 |
| Mailbox: MSFLG set, an IOP thread polling it sets SMFLG | 284 | 268 | 268 |
| SIF command over SIF1, answered from its handler over SIF0 | 5,738 | 13,236 | 4,768 |
| RPC call to a server that returns at once | 18,330 | 22,266 | 13,214 |

The mailbox doesn't depend on the lookahead, since the EE's reads of SIF registers wait for the
IOP, and it comes within 6%. A SIF command does: at the usual lookahead it takes 2.3 times the
console's time, the lookahead's delay on the answer dwarfing everything else, and at 512 it's 17%
quick. An RPC, two crossings with more software on both sides, is 21% slow at 8,192 and 28% quick
at 512. So neither lookahead is right: the long one was nearer for RPC only because its delay
made up for CPUs that run faster than the console's, as the EE does at a cycle an instruction.
Getting these right needs both the SIF's own latency and the CPUs' timing; a SIF register read
alone costs the EE about 4 cycles more on the console than here.

### The EE isn't one cycle an instruction

*Measured* with `scripts/ee-timing`: loops of one instruction timed with Count on the console,
against the emulator's one cycle for every instruction. The console issues two ALU instructions
a cycle when they don't depend on each other, and code that fits the instruction cache runs at
0.51 cycles an instruction. Everything that waits costs more: MULT 4 cycles, DIV about 37, the
FPU's add and multiply 4, its divide and root 7, `rsqrt.s` 13; a load's result 2 cycles after a
hit, a data cache miss about 37 (52 off RDRAM's open page), an uncached load about 30, an
uncached store about 6, a register read 10 (GIF_STAT 16, the GS's CSR 84), and code that misses
the instruction cache about 3 cycles an instruction. [ee-hardware.md](ee-hardware.md) has the
table. Every unit measured so far has been timed against an EE that runs these at one cycle.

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
([ee-hardware.md](ee-hardware.md)) made each timeout 3.7 times longer, which is what showed it.

### VPU_STAT says when VIF0 is working, and Katamari waits on it

*Measured* with `scripts/vpu-stat-probe`: transfers to VIF0 started as Katamari Damacy starts
them, with VPU_STAT, VIF0_STAT and D0_CHCR read as fast as the EE can. VPU_STAT's bit 7 is set
while VIF0 works through a transfer, and stays set after the channel stops until VIF0 has
finished. After an UNPACK and an MSCAL it hands over to bit 0, VU0 busy, with no moment of 0
between. (An MSCAL sent alone shows VIF0 decoding, but not bit 7, for about 140 cycles.)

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
show while a program VIF0 started runs, still read differently.

### Games' EE code runs up to twice as fast here as on the console

*Modelled* with `src/ee/ee_cost_model.h`, checked against every `ee_timing` test: the caches,
dual issue and latencies the console showed, over each benchmark scene. Six of eight scenes would
take 1.2 to 2.3 times the EE cycles the emulator charges, mostly in data cache misses, which
Katamari, Disgaea and FFX's ruins take one of every 70 to 90 instructions; GT4 misses the
instruction cache once every 80. Sonic, an emulator of tight cached code, comes out slightly
faster on the console, its pairs outweighing its misses. A store miss isn't absorbed: it fills
its line and waits as a load miss does, about 40 cycles with the write-back of the dirty line it
replaces, which adds about 18 to any miss (`ee-timing`'s store tests).
[ee-hardware.md](ee-hardware.md) has the table.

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
VIF1's writes to carry their times to VU1's loads ([rethinking-time.md](rethinking-time.md)).

Undone on 2026-11-18 for the JIT, which is the playable emulator's and may differ in time
([layers.md](layers.md)): compiled blocks run whole again, and SotC's opening may end a moment
apart compiled. The interpreter, the reference's, still stops where a burst ends.

### The EE doesn't wait for memory until it must

*Measured* with `scripts/ee-timing`'s mixed pairs, 2026-11-18. A load that misses the data cache,
or reads uncached memory or a register, doesn't stop the EE: four ALU instructions after each
miss in a chain cost nothing, three after each register read cost nothing, and a store that hits,
or a branch, goes straight past a read in flight. What waits is the next access that needs the
bus, since two misses take it one after the other, and the first instruction to use the value: a
register's comes about 12 cycles after the read issues, though the next read can go at 10. A hit
goes ahead under a miss, as do instructions using it. Stores that miss don't block either. So the
cost model, which made every wait block, overstated what misses cost games; the timed core
(`--timed-ee`) has the bus and late values instead.

### Taken branches cost a cycle by where their delay slot falls

*Measured* with the same probe. A taken branch whose delay slot is in the next doubleword costs a
cycle: `b` to the word after its slot goes at 2 cycles a branch with the slot there, and at 1 with
the slot beside it. The bubble is in fetch, which brings a doubleword a cycle, so it only shows
when issue keeps up: a loop of 16 NOPs takes 11 cycles a round when its branch's slot is in the
next doubleword and 10 when it isn't, but a loop of 16 loads takes 17 either way. The first loops
measured happened to have their slots beside them, which made a loop's branch look free. A
branch-likely that skips its slot costs about 3 cycles more, as a wrong guess would; JR costs a
cycle more than J. MFC0 and SYNC pair with ALU instructions; independent MULTs go one every 2
cycles, with MULT1 in a pipe of its own; MFLO can follow MULT by 3 cycles, though rd takes 4.

### A SYNC.P that never runs slows a loop

*Measured* with the same probe: the first loops each started at 4 mod 8, after the SYNC.P that
follows the read of Count, and those issuing one instruction a cycle took 2 to 4 cycles a round
more than the same loops elsewhere. With a SYNC.P put before the loop on purpose it does it again
(21 cycles a round against 17); a SYNC, a load or a NOP there doesn't, nor does the SYNC.P before
a loop that issues two a cycle. It's fetched with the loop's first instruction, in the same
doubleword, and holds the pipeline though it's thrown away. The timed core leaves it out.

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
(`scripts/iop-timing`, [iop-hardware.md](iop-hardware.md#the-iops-own-timing)), main memory
through KSEG0 behaves as if cached for loads, 1 KB in lines of 16 bytes, while the scratchpad
still answers at `0x1F800000`; and code of 8 KB runs from the instruction cache without missing.
The multiplier and divider are the PlayStation's: MFLO waits 6, 9 or 13 cycles by the size of
MULT's first operand, and 36 after DIV. A load from uncached memory takes 7 cycles, a register
read 5 to 38, and code too big for the cache about 2 an instruction. The emulator charged a
cycle for every one of them. Modelled, they brought the SIF's round trips from 15-30% short of
the console's to within 5%: what had looked like the SIF's latency was mostly the IOP's speed.

## Still unexplained

- What the block at `0x1A000000` is.
- What `0x1000F100`–`0x1000F150`, `0x1000F410`–`0x1000F490` and `0x1000F500` do.
  The BIOS tolerates them reading as zero so far.
- How the GS finds depth's reciprocal: by the area's bits alone, it sometimes errs high at
  about the 32nd bit, never for areas of 9 significant bits or fewer (`z-reciprocal-sweep`).
- How AA1 decides the pixels at a triangle's corners and a line's ends, and whether an AA1
  line's pixels are tested against Z.
- How the EFU divides and takes roots, whose last bit no threshold explains, and how EATAN
  reduces its argument, being near everywhere where the manual's series is only near 1.
- How long the SYNC.P fetched before a loop holds it: 4 cycles a round for loads, SYNC, MFC0 and
  `add.s`, 3 for a chain of loads, 2 for a chain of `addu`, nothing for NOPs.
- Why a loop of 16 dependent `addu` costs 19 cycles a round when it starts on a doubleword and 17
  when it doesn't, when loads and NOPs follow the fetch rule.
- How the IPU's inverse DCT rounds near halves: two coefficients differ from the exact transform
  by 1 only within 0.021 of a half, and no fixed-point transform tried fits.
- Why the level of detail on steep triangles fits no one sample point in its 2x2 block.
- `DMACINTEN`'s reset value, and whether SIF needs its SBUS interrupts.
- How the IOP's timer gates behave, which aren't modelled.
- What the writes to CDVD registers `0x1F402006` and `0x1F40203A` do.
- What the SPU2's attribute bit 0 does, which every game sets on core 1, and whether bit 15
  silences a core's input.
- Why the SPU2's reverb sometimes leaves -2 where the emulator leaves -1 around a burst.
- What bit 4 of the SPU2's IRQ flags (0x7C2) is, which comes and goes with no IRQ.
- What a GS transfer in format 0x3F writes, and where.
- Why two of VIF1's filled V3-32 vectors take the element before the next vector's start.
- What the EE's DMAC access does while the scratchpad channel feeding the MFIFO waits for room,
  and exactly when the ring counts as full; a probe of it could hang the console.
- Why the CDVD's reads stream four times slower from partway into an ECC block.
- Why the CDVD's reads with N 0x08 pause every 64 sectors, and why at speed 0x02 they stream
  slower towards the outside of the disc.
