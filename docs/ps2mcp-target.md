# The emulator as a ps2mcp target

The design, 2026-12-04, for step 4 of the plan agreed on 2026-12-03, all of which is built:
"Progress", at the end, says what each piece showed, and "Using it" how to start one. It
follows ps2mcp's wire protocol, version 1.0 (`../ps2mcp/docs/protocol.md`), which already has
a place for an emulator: a target of kind 2, saying in HELLO what it can do.

## What it's for

The same question put to the console and to the emulator, by the same tool, and the answers
set side by side. Today that takes a probe program, a recording and `scripts/fpu-probe`. With
the emulator a target, a question asked of the console in a sitting (a register read after
three writes, a program's output, a picture) is asked of the emulator in the same words.

It doesn't replace the recorded suites. Those stay as they are: recorded under ps2link, run
by `scripts/accuracy-status`. This is for the questions before a probe exists.

## The shape

The protocol is built into the emulator, as a third way of running it beside the batch run
and the window:

```
ps2emu --bios <bios> --target <port>        (with --reference, or any other machine's options)
```

It boots the BIOS to the point where `--elf` starts a program today, keeps that machine as a
saved state in memory, and listens on the port, on this computer only (19779 is the protocol's). The MCP server is
started with `--target 127.0.0.1` and finds an emulator there.

The other way, running ps2mcp's own loader inside the emulator, needs a network adapter
emulated, which was left out of the plan. It would also put the loader's changes to the
console (its TLB trap on the GS's page, its vertical blank handler, its IOP reset) into every
answer. Built in, the emulator is a target with no loader at all.

Three parts:

| Part | Where | What |
|---|---|---|
| The protocol | `src/target/` | Frames to and from bytes, and each request answered against a `Ps2`. Our own code, written from the protocol's description. It takes a link it's given, so tests feed it frames with no socket |
| The link and the loop | `src/app/` | The TCP socket, and the loop below |
| What the machine lends it | `src/ee`, `src/gs`, `src/iop` | A few small things, listed with each request below |

## Time

The machine's time moves only while a program runs. The loop:

1. With no program running, wait for a request and answer it.
2. With one running, run a hundredth of a second of guest time, then answer whatever
   requests have come, and go round. Slices change no result: `--cut-steps` already holds
   the machine to that.

It runs as fast as it can and doesn't wait for the wall clock. The host's timeouts are in wall
seconds (10 for a request, 30 for a sequence or a program by default), written for a console.
The playable emulator is quicker than those need. The reference is far slower than a console,
so a long program under `--reference` wants a longer `timeout` given to `run`; nothing in the
protocol needs changing for it.

A program that never ends (ours sleep at their end) would keep a core busy for ever. So once
a program has run a minute of guest time with no request made, the loop stops running it
until the next request comes. The minute is an option.

## Starting, ending and stopping a program

**Idle** is the machine as the saved state has it: the kernel up, the EE about to start
OSDSYS, which is where `--elf` takes over now. As built, the EE waits there in a loop in
memory of the target's own, with what it was about to do kept ("Progress").

- **RUN** for the EE reads the ELF from the host with FILE requests, as the protocol says,
  loads it, and starts it through the kernel's ExecPS2, so that its arguments and its thread
  are the kernel's doing as they are under a loader on a console. (`--elf` jumps to the entry
  point with no arguments; it could then start programs the same way.)
- **EXIT** is the kernel's Exit being reached: its argument is the code. The machine goes
  back to idle.
- **EXCEPTION** is an exception of the first level, other than an interrupt or a system
  call, taken while the kernel's handler for it is still the one that was there when the
  program started. A program that puts its own handler in, as `cause_probe` does, isn't
  ended. The frame is the registers at that moment, read straight from the machine.
- **STOP** and **RESET** load the saved state. Nothing of the program is left, which is more
  than a console can promise. RESET closes the link first, as the protocol says a target does.

So every program starts from the same machine, to the cycle. A console doesn't: its Cause
alone carries the last program's history. The identity says `starts_from=saved_state`.

`host:` files a program opens go to the host as FILE requests too. `HostFiles` gets a second
backing beside its folder. Those requests are made from inside a run, on the IOP's thread in
the playable emulator, so the link takes a lock and reads frames while it waits for its reply.

## Memory

READ and WRITE go through the EE's bus or the IOP's, at the address as the kernel sees it:
kseg0 and kseg1 stripped, anything else through the TLB as it stands. A width of 1 to 16 is
that many accesses of that width through the bus, so a hardware register sees them exactly as
it would the EE's own; a width of 0 copies memory and touches no device. An address with
nothing there answers BAD_ADDRESS.

These are made between slices, with every domain brought to the same time first. They cost
the guest nothing, where on a console the stub's code runs to make them. The caches aren't
touched either: a WRITE to code is seen at once, since the emulator's caches hold no data.

## Sequences

This is the choice that matters most. A sequence is for measuring: the cycles between one
access and the next. Two ways to answer it:

1. **Made by the emulator from outside.** Each step is done on the bus directly. Values come
   out right. Times don't mean anything: the cycles a step takes would be a number chosen by
   us.
2. **Run by the EE.** The sequence is translated into EE code (each step a few instructions,
   REPEAT a loop, results stored to a buffer), and the EE runs it in the program's place,
   its registers kept and put back. TIME is a read of Count. The cycles come from the same
   timing model everything else is charged by, and none is invented.

**The second is the one proposed.** CALL is then the same mechanism with the host's code in
place of ours. The code and its results live in a page of memory of the target's own, at a
physical address a PS2 has nothing at, reached through kseg0, so a program's memory isn't
written. With the interrupts-off flag, Status's IE is cleared for the length of it.

What it won't match is the console's overhead for a step, 61 cycles between two TIMEs there:
the stub's code and ours differ. That's what the protocol already says to do about it: measure
against an empty pair of TIMEs in the same sequence, on each target.

The first way stays useful for one thing, the IOP: a sequence there would be answered from
outside at first, values only, and the capability SEQUENCE_IOP left off until it's the IOP
running it.

## The picture, the display and the controller

- **SCREENSHOT** with no rectangle is the frame being shown, as `--dump-frame` writes it,
  in format 0. With a rectangle it reads the GS's memory in the storage mode asked for, as a
  console's readback does, through the code that answers a program's own readback.
- **DISPLAY** is the GS's privileged registers as written. The GS keeps them already; it
  needs a bit for each that has been written and a count of the writes.
- **PAD** sets the first port's controller, as `--press` does. The second port answers
  UNSUPPORTED until there's a second controller. The count of polls is one the pad keeps.

## The debugger, last

Held means the whole machine stopped, not only the program's threads: nothing else runs, and
time stands still. That's simpler and kinder than a console's, and it's a difference: on a
console interrupt handlers go on being called under a held program.

- **STATE, REGISTERS, EXTRA, VU0** and their setters read and write the machine directly.
- **HALT** holds at the next instruction of the program's, as a console's does, and not at
  once as this note first had it: at once could be the middle of the kernel, with a frame
  that isn't the program's. **STEP** runs one instruction, or a branch and its delay slot.
  An instruction of the program's is one run in user mode.
- **FLAGS** as described: hold at an exception that would have been an EXCEPTION, and hold
  at a program's first instruction.
- **WATCH** uses the rules measured for the breakpoint registers (`ee-hardware.md`), with
  a second set of registers that are the target's and not the guest's, so that a program
  using BPC itself is left alone and can't see the watch. In user mode only, as a console's.
- **Breakpoints** are the host's, a `break` written over an instruction, and need nothing
  from the target but holding at an exception.

## What it says it can do

| Capability | First | Later |
|---|---|---|
| MEMORY_EE, MEMORY_IOP, RUN_EE, HOST_FILES, RESET, LIVE | yes | |
| SEQUENCE, CALL, SCREENSHOT, DISPLAY, PAD | | yes |
| DEBUG | | last, and built |
| RUN_IOP, SEQUENCE_IOP | | not planned: a module is loaded by the IOP's kernel, which wants code of ours run on the IOP to ask it |
| SAVESTATE | | when the protocol describes it; the machine can already |
| DETERMINISTIC | yes, as "Decided" says | |

The identity gives the machine (`reference`, `playable` or `realtime`), the emulator's
commit, the BIOS's `romver`, and the registers a console gives (`ee_prid` and the rest) as
the emulator has them.

## How a console's answers will differ, by design

Worth having in one place, since side by side is the point:

- **No loader.** No TLB trap on the GS's page, no vertical blank handler, no resident thread.
  The IOP is as the BIOS's boot left it, with its sound module, where ps2mcp's console has
  reset it with nothing. In this the emulator is nearer the console under ps2link.
- **Every program from the same state.** A console keeps what the last one left.
- **Requests cost the guest nothing,** sequences and calls apart.
- **Held is the whole machine.** The hundredth of a second a hold falls in is finished with
  the EE waiting, interrupts off, and time then stands still; a SEQUENCE asked of a held
  program moves it for as long as it takes, still with no handler called.
- **A hold costs the program nothing** but what the kernel's handlers find changed by the
  time they're next called: no exception is taken, so Cause, EPC and the kernel's stack are
  as the program left them. A console's holds go through its exception handlers.
- **The watch catches the GS's registers** at `0x12000000`, which a console's can't.
- **A load watched for its value** is held two instructions on, as the breakpoint registers
  were measured to. Where that's a delay slot the frame's EPC is the branch's, with Cause's
  BD set, and the program goes on from the slot itself.

## The order of work

Each a commit, with tests fed frames through a link in memory:

1. Frames, HELLO, PING, and the loop with nothing to run.
2. Memory, both spaces.
3. RUN, TTY, EXIT, EXCEPTION, STOP, RESET, and the host's files. From here ps2mcp's `run`
   and `output` work against the emulator.
4. SEQUENCE and CALL, run by the EE.
5. SCREENSHOT, DISPLAY, PAD.
6. Side by side. As first written this was a script putting one question to both targets
   through ps2mcp's Python session. A console takes one host at a time, though, and ps2mcp's
   server is the one that has it, so a script of ours can't ask the console while the server
   is up. What's built is `scripts/target`, which starts the emulator as a target, and the
   way to set the two side by side is a second ps2mcp server for it beside the console's
   ("Using it", below): the same tool, asked twice.
7. The debugger.

After step 3 ps2mcp's own test programs (`../ps2mcp/console/tests/`) are a check from
outside: each should end in the emulator as its notes say it ends on the console.

## Decided

Naomi's answers, 2026-12-04, to the four questions this note ended with:

1. **Sequences are run by the EE,** not made from outside first.
2. **The target claims DETERMINISTIC,** and its identity says what that covers:
   `deterministic=from_idle_or_held`. With no program running, or one held, time is stopped
   and a request lands on the same state every time. A program run from idle gives the same
   output and times every run. A request made while a program runs lands wherever the slices
   have got to, which the host's timing decides: the target is as deterministic there, and the
   state it's asked about isn't the same. A measurement that must repeat is made held or from
   idle. Reads of memory during a run cost the guest nothing and don't change what follows.
3. **The playable emulator is the default** for `--target`, with `--reference` for the other.
4. **The watch is for user mode only,** as a console's.

## Using it

```
scripts/target                      # the playable emulator, on port 19779
scripts/target --reference          # the reference: every timing measured, and slow
```

Then ps2mcp's server with `--target 127.0.0.1` and `--root` this folder, so that `host:`
files and programs are found where they are for the console. For Claude Code, beside the
console's server:

```
claude mcp add ps2mcp-emotion -- ../ps2mcp/.venv/bin/ps2mcp --target 127.0.0.1 --root "$PWD"
```

A question for the console goes to `ps2mcp`'s tools and the same one for the emulator to
`ps2mcp-emotion`'s. The loader rule stands (`tests/hardware/README.md`): this is for asking,
and suites are recorded under ps2link.

## Progress

- **2026-12-04, the first piece:** `src/target/` has the frames and a target that answers
  HELLO, PING and RESET; `--target <port>` boots to idle and serves one host at a time on the
  loopback address. Booting took two passes then, to stop a little before OSDSYS; it's one
  now (see "sequences" below). A machine has to be made where it stays: one moved after it
  was made hung a tenth of a second into the boot, which wasn't looked into further.
- **2026-12-04, memory:** READ and WRITE in both spaces. Tried against a booted playable
  machine with its domains on threads: RAM, the scratchpad, the kernel's kuseg, and registers
  of the EE's, the GS's, the GIF's, VIF1's and the IOP's all answer between runs. The machine
  that was saved at idle is the one kept. Making one
  that draws on the GPU took 21 seconds here each time, against 37 ms on the CPU, which is
  what a STOP will cost: the graphics driver's shader cache stood at its full size, and may
  not have been taking the pipelines. Not looked into. (That was it, found on 2026-12-06: the
  emulator now keeps its pipelines itself, and a machine on the GPU takes 0.3 seconds to make,
  [discoveries.md](discoveries.md).)
- **2026-12-04, programs:** RUN, STOP, the TTY, EXIT and EXCEPTION events, and `host:` files
  over the link. ps2mcp's own session code (`../ps2mcp/src/ps2mcp/session.py`) runs its
  `hello_ee`, `exit_test` and `crash_test` in the playable emulator and the reference: the
  arguments arrive, the files are read and written, the exit code comes back, and the crash
  is reported with Cause `0x70008008`, the console's value. `breakpoint_probe` run through
  the target prints the console's 434 lines, and two runs print the same bytes. How it came
  out against the design:
  - A program is started by ExecPS2 as planned, the call made as if the instruction at
    OSDSYS's entry had been a SYSCALL.
  - A program's end is seen through a watch on the EE's exceptions: the kernel's Exit ends
    it, and so does any other exception but one the program has asked the kernel for, with
    SetVCommonHandler or SetVTLBRefillHandler. That stands in for "the kernel's handler is
    still the one that was there", and needs nothing of the kernel's insides.
  - After an EXIT or an EXCEPTION the machine stands as the program left it, to be read,
    and the next RUN makes a new one. STOP makes the new one at once.
  - The console takes its writes, as a loader's does: without that the BIOS's own drops most
    of what a program prints after it has opened a file, which is the fourth of ps2mcp's
    notes.
  - What's printed is sent after each hundredth of a second, the EE's and the IOP's apart.
  - `scripts/check-system`'s `target` check runs `cause_probe` twice through the target
    with `scripts/target_host.py`, a host in a page of Python.
- **2026-12-04, sequences:** SEQUENCE and CALL, run by the EE as designed
  (`src/target/sequence.cpp` translates the steps). ps2mcp's `measure` works against the
  playable emulator and the reference, at idle, while a program runs and after a STOP. An
  empty pair of TIMEs is 2 cycles apart, where a console's is 61; a read of a timer's
  count between two is 16 in the reference once the code is in the cache and 58 the first
  time, since the reference's caches are the timing model's. The first sequence after a STOP
  gives the cycles the first after the boot gave, to the cycle, in both machines. What was
  settled in building it:
  - **The EE waits in the target's own memory.** 16 MiB at physical `0x1B000000`, where a PS2
    has nothing, hold a loop of one branch, the sequence's code and constants, its results and
    a stack for called code. Idle is now the EE sent there from OSDSYS's entry, in kernel
    mode with interrupts as they were, and what it was at kept. So the boot is one pass and
    makes one machine, idle is exactly at the entry, and RUN starts the program from what was
    kept with no breakpoint to wait for.
  - **A sequence borrows the EE** from the program, or from where it waits, and gives it
    back: the general registers, HI and LO, SA, where it was, Status, EPC, ErrorEPC, BadVAddr
    and Cause's code and delay-slot bit. The FPU's registers aren't kept: called code that
    uses them changes the program's.
  - **Each result goes to a slot of 16 bytes** with one `sq`, and the reply takes each one's
    width from its slot. A step costs the access, an `lui` for its address, the store, and
    two `addiu`, for where the next result goes and for the count of steps done.
  - **DELAY and WAIT go by Count**, so a delay is at least its cycles whatever a loop costs.
  - **Time moves for a sequence even at idle**, by its own length and the rest of the step
    it ended in: the machine runs in steps that double from 256 cycles to a hundredth of a
    second until the code says it's done. A sequence that hasn't ended in 25 seconds of the
    machine's time is answered TIMEOUT, as a console's.
  - **A step that raises an exception** ends the sequence with FAULT and what came before,
    seen by the same watch that sees a program's end. An address with nothing at it reads
    as zero and raises nothing, as it does for a program in the emulator.
  - **For the IOP, nothing yet:** a sequence for it is answered UNSUPPORTED, not made from
    outside as the design had it for a start.
- **2026-12-04, the picture, the display and the controller:** SCREENSHOT, DISPLAY and PAD.
  ps2mcp's `display_test` runs to "0 wrong" and exits 0, and its `display` then gives the
  registers the test says it wrote. A screenshot is the frame as `--dump-frame` writes it,
  or a rectangle of the GS's memory in a 32, 24 or 16-bit format; the textures' formats are
  answered BAD_REQUEST. DISPLAY's count of writes starts at a program's start. PAD sets the
  first port's controller and counts its polls; the second port is UNSUPPORTED, and a
  controller "taken out" is one with nothing pressed, since the machine's is always there.
  What's set stays through every new machine. The polls are counted in the SIO2 and not the
  pad: a saved state keeps the pad as its bytes, and a counter in it made every state saved
  before unreadable, which the scenes' check caught.
  - **ps2mcp's `pad_test` doesn't get as far as reading the controller.** It enables the
    vertical blank's interrupt before it adds its handler; the interrupt is already waiting
    in INTC_STAT, the kernel says "# INTC(2) Handler does not exist." and reaches a `break`
    at `0x80000dc0`, which the target reports as the EXCEPTION it is. The plain emulator
    stops at the same message with `--elf`. On a console under ps2mcp the loader's own
    vertical blank handler is there to take it. Whether a console with no such handler does
    what the emulator does isn't known: asking it risks a hang, so it waits to be asked for.
  - The target hadn't been saying it could do sequences and calls: ps2mcp's `measure`
    doesn't look. It says all it can do now, and a test holds it to that.
- **2026-12-04, the debugger:** DEBUG and HELD, all of it. The EE's interpreter asks a
  debugger outside the machine (`EeHostDebug`) before each instruction in user mode: a hold
  at the next, or after one, and a data breakpoint by the rules measured for the EE's own
  with registers that are the target's, which the guest can't see. The JIT gives way to the
  interpreter while either is set, as it does for the guest's breakpoints. A held program
  is the EE waiting in the target's memory with its registers kept, as at idle.
  - Through ps2mcp's own session, on the playable emulator and the reference alike:
    `debug_test` held at its entry, at a breakpoint in `add`, stepped three times, at its
    own `break`, and sent past it to exit with 110; `watch_test` held at each store to
    `watched` and not at those to `other`, and at the load of 1 by its value; `hang_test`
    halted, stepped and sent on; `crash_test` held at its TLB miss with the bad address.
  - `check-system`'s target check runs the probe once more held at its entry, stepped and
    sent on, and it prints what it printed without.
  - FPU registers are read from the machine as they stand, and a sequence's CALL made
    under a hold may change them: still open.
  - An exception taken with EXL already set, the kernel's own, would be held with an EPC
    that isn't its: not seen, and not guarded against.
