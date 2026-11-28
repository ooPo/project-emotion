#pragma once

#include "common/types.h"

#include <cstddef>
#include <span>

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
    u64* linked;          // Counts blocks run this way, or null to count nothing
    u64* instructions;    // Counts their instructions, or null
    s32 count_offset;     // Count, in the guest state
    s32 compare_offset;   // Compare, in the guest state
};

// The link check: a routine that every exit calls with its link in RCX and the cycles its block
// has counted in EDX. It returns the linked block's way in, in RAX, when the link holds and the
// block fits, having moved R14 to carry the cycles not yet reported: the link's epoch is the
// current one, its address the target's if it's for a dynamic exit, which compares R12, Count
// doesn't reach Compare on the cycles carried or the next block's, and the run has them.
// Otherwise it returns zero, with R14 as it was. It uses RAX, RDX, RSI and RDI.
//
// Where each of the EE JIT's routines starts, from the buffer's start, and how much they take.
struct EeRoutines {
    std::size_t enter;          // Into a block: the state, the JIT, the block and the fast pages
    std::size_t exit;           // Back out, with the cycles left unreported in RAX
    std::size_t link_checks[2]; // For an exit to a fixed target, and to one in R12
    std::size_t unlinked;       // Where an exit goes when its link doesn't hold
    std::size_t size;
};

// The routines, written into the start of `into`, for x86-64 or AArch64: the way in and out that
// every guest's blocks use (ir_x64.h), and the link checks and unlinked path after them. `chain`
// is EeJit's chain().
EeRoutines assemble_ee_routines_x64(std::span<u8> into, const EeLinkCheck& check,
                                    const void* chain);
EeRoutines assemble_ee_routines_a64(std::span<u8> into, const EeLinkCheck& check,
                                    const void* chain);

// The same for the host this runs on.
inline EeRoutines assemble_ee_routines(std::span<u8> into, const EeLinkCheck& check,
                                       const void* chain) {
#if defined(__aarch64__)
    return assemble_ee_routines_a64(into, check, chain);
#else
    return assemble_ee_routines_x64(into, check, chain);
#endif
}
