#pragma once

#include "common/types.h"
#include "ee/ee_state.h"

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
};
