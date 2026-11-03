#pragma once

#include "common/types.h"
#include "ee/ee_state.h"

#include <functional>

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

    // Replaces what's left of the current run's budget. A device access can schedule an event, so
    // a run must be able to end sooner than it planned.
    virtual void set_remaining_cycles(u64) {}

    // Calls `action` once, when execution first reaches `address`, before that instruction runs.
    // `action` may change the state, such as to continue somewhere else.
    using Breakpoint = std::function<void(EeState&)>;
    virtual void set_breakpoint(u32, Breakpoint) {}

    // Whether the last run ended in a loop that only waits for something to happen, so that the
    // EE can stay idle until it does.
    virtual bool ended_idle() const { return false; }

    // Drops anything derived from guest memory, such as compiled code, because the memory was
    // replaced, as by loading a state.
    virtual void forget_code() {}
};
