#pragma once

#include "common/state_archive.h"
#include "common/types.h"
#include "ee/ee_state.h"

#include <functional>
#include <string_view>
#include <utility>
#include <vector>

// A way of executing EE code, such as an interpreter or a JIT.
class EeEngine {
public:
    virtual ~EeEngine() = default;

    // Executes until about `max_cycles` have passed, finishing at an instruction boundary, and
    // returns the cycles spent that take_elapsed_cycles() hasn't already reported. `max_cycles`
    // is always at least one, and at least one cycle must pass in total, or time would stop.
    virtual u64 run(EeState& state, u64 max_cycles) = 0;

    // Reports the cycles spent so far in the current run, so that the EE can bring guest time up
    // to date before a device access. Each cycle is reported once.
    virtual u64 take_elapsed_cycles() { return 0; }
    // The same, without taking them.
    virtual u64 elapsed_cycles() const { return 0; }

    // Replaces what's left of the current run's budget. A device access can schedule an event, so
    // a run must be able to end sooner than it planned.
    virtual void set_remaining_cycles(u64) {}

    // How many cycles the run may go past its budget, to stop where it would in any run: see
    // Process::cycles_may_pass(). Set before each run, and with each new budget.
    virtual void set_may_pass(u64) {}

    // Calls `action` once, when execution first reaches `address`, before that instruction runs.
    // `action` may change the state, such as to continue somewhere else.
    using Breakpoint = std::function<void(EeState&)>;
    virtual void set_breakpoint(u32, Breakpoint) {}

    // Whether the last run ended in a loop that only waits for something to happen, so that the
    // EE can stay idle until it does.
    virtual bool ended_idle() const { return false; }

    // Counts reads of another domain, which a poll loop's last pass made if the count moved
    // during it. Such a loop can't hear of a change there, so the EE looks again before long.
    using ReadCount = std::function<u64()>;
    virtual void watch_remote_reads(ReadCount) {}
    virtual bool idle_polls_another_domain() const { return false; }
    // When a poll loop that ended the run idle would read differently with only time passing,
    // as a timer's count does, in ticks; the EE looks again by then. ~0 for never.
    virtual u64 idle_changes_at() const { return ~u64{0}; }

    // How much of the last run an idle or poll loop skipped, rather than ran. The run reports it
    // as spent, but where the skip ends depends on where the run was told to stop, so the EE
    // goes idle from where it really got to, and the scheduler moves it on from there.
    virtual u64 skipped_cycles() const { return 0; }

    // Drops anything derived from guest memory, such as compiled code, because the memory was
    // replaced, as by loading a state.
    virtual void forget_code() {}

    // What it keeps between runs that changes what later runs do, such as a poll loop under
    // way. A run can stop anywhere, so this goes into saved states.
    virtual void serialize(StateArchive&) {}

    // The realtime machine's licences (docs/realtime-mode.md): poll loops that ask through a
    // call skipped as others are, and a thread that only spins on system calls not run.
    virtual void follow_call_polls(bool) {}
    virtual void skip_spinning_threads(bool) {}
    // Whether a JIT compiles the FPU's branches as it does the others, where otherwise they end
    // a block for the interpreter. The same results a few cycles apart, which is enough to
    // change what Shadow of the Colossus draws, so it's the realtime machine's to take.
    virtual void compile_fpu_branches(bool) {}

    // Counts of what it did, by name, for reporting how the time went.
    using Counts = std::vector<std::pair<std::string_view, u64>>;
    virtual Counts counts() const { return {}; }
};
