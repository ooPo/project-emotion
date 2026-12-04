#include "ee/ee_state.h"

namespace {

constexpr u32 reset_vector = 0xBFC00000;
constexpr u32 tlb_random_upper_bound = tlb_entry_count - 1;

} // namespace

void EeState::reset() {
    gpr = {};
    hi = {};
    lo = {};
    sa = 0;
    cop0 = {};
    debug = {};
    perf = {};
    fpr = {};
    fcr31 = fcr31::fixed;
    acc = 0;
    tlb = {};
    scratchpad = {};
    cp0_condition = false;
    stall = 0;
    accelerated_line = no_accelerated_line;
    timing = {};

    jump_to(reset_vector);
    cop0[cop0::random] = tlb_random_upper_bound;
    cop0[cop0::status] = cop0::status_erl | cop0::status_bev;
    cop0[cop0::cause] = cop0::cause_at_reset;
    cop0[cop0::prid] = (cop0::prid_implementation << 8) | cop0::prid_revision;
}
