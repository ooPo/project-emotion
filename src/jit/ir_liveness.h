#pragma once

#include "common/types.h"
#include "jit/ir.h"

#include <vector>

// What any back end needs to know of a block's values before it allocates registers to them
// (docs/jit-ir.md).
namespace ir {

struct Liveness {
    std::vector<u32> last_use; // The last operation each value is used by, or its own
    // Whether each value outlives a call, which leaves no caller-saved register as it was.
    std::vector<bool> spilled;
    // A compare whose only use is a guard, a conditional exit or a select straight after it,
    // constants aside, sets the host's flags for that one to test, rather than making a value.
    std::vector<bool> fused;
    std::vector<Value> fused_into; // For such a user, the compare
    // With `fold_addresses`: an Add of a constant whose only use is a memory access's address,
    // which the access makes as its displacement rather than a value. Its first operand lives to
    // the access.
    std::vector<bool> folded;
};

bool is_compare(Op op);

// With `ends_are_calls`, a group's end counts as a call, its fallback's, which leaves no
// caller-saved register as it was; a back end that keeps what lives past it itself, on the
// fallback's way alone, passes false.
Liveness analyse(const Block& block, bool fold_addresses = false, bool ends_are_calls = true);

} // namespace ir
