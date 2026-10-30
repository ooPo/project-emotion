#pragma once

#include "common/types.h"
#include "ee/ee_state.h"

// A way of executing EE code, such as an interpreter or a JIT.
class EeEngine {
public:
    virtual ~EeEngine() = default;

    // Executes until about `max_cycles` have passed, finishing at an instruction boundary, and
    // returns the cycles spent. That must be at least one, or time would stop. `max_cycles` is
    // always at least one.
    virtual u64 run(EeState& state, u64 max_cycles) = 0;
};
