#pragma once

#include "common/types.h"

#include <vector>

// What a block's exit checks to go straight on to the block it last led to, without returning to
// C++. Offsets are into the exit's link, and into the guest state, which RBX points at.
struct EeLinkCheck {
    s32 entry_offset;     // The next block's way in, or null
    s32 epoch_offset;     // The link epoch it was made in
    s32 length_offset;    // The next block's length, in instructions
    s32 cycles_offset;    // And in cycles
    s32 pc_offset;        // The address it was made for, for an exit whose target is in R12
    const u64* epoch;     // The link epoch now
    const u64* remaining; // The cycles left in the run
    u64* linked;          // Counts blocks run this way
    u64* instructions;    // Counts their instructions
    s32 count_offset;     // Count, in the guest state
    s32 compare_offset;   // Compare, in the guest state
};

// Assembles, for the address `at`, a routine that every exit calls with its link in RCX and the
// cycles its block has counted in EDX. It returns the linked block's way in, in RAX, when the
// link holds and the block fits, having moved R14 to carry the cycles not yet reported: the
// link's epoch is the current one, its address the target's if `dynamic`, which compares R12,
// Count doesn't reach Compare on the cycles carried or the next block's, and the run has them. Otherwise it returns zero, with R14 as it was. It uses RAX, RDX, RSI and RDI.
std::vector<u8> assemble_link_check(const u8* at, const EeLinkCheck& check, bool dynamic);
