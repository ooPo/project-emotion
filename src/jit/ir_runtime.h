#pragma once

#include "common/types.h"

#include <array>
#include <cstddef>
#include <functional>
#include <span>
#include <vector>

// What both of the IR's back ends (docs/jit-ir.md) share with the guests' JITs: the frame blocks
// run in, what a guest's JIT provides that compiled code goes through, the routines every block
// runs inside, and where a compiled block was placed. ir_x64.h and ir_a64.h say which host
// registers hold what.
namespace ir {

// The frame: `spill_slots` eight-byte slots at its bottom for values that must outlive a call, and
// `vector_slots` sixteen-byte ones above them for vectors, `frame_bytes` in all.
inline constexpr u32 spill_slots = 16;
inline constexpr u32 vector_slots = 16;
inline constexpr u32 frame_bytes = spill_slots * 8 + vector_slots * 16;
// What AArch64's routines take off SP below their saved registers: the slots, and 8 bytes more,
// kept 16-byte aligned.
inline constexpr u32 routines_room_a64 = (frame_bytes + 8 + 15) & ~15u;

// What the guest's JIT provides that compiled code goes through. A guest whose blocks are
// functions, returning rather than exiting to linked blocks, as the VUs' are, sets `exit` alone.
struct Runtime {
    // The guest PC and the next one, in the state, which exits and calls out set; negative for a
    // guest whose calls out need no PC.
    s32 pc_offset = -1;
    s32 next_pc_offset = -1;
    s32 load_table_offset = 0;  // The fast-page tables: entries of a 32-bit page number, padding,
    s32 store_table_offset = 0; // and a host pointer, 16 bytes each
    u32 page_bits = 12;
    u32 page_entries = 1;
    const u8* exit = nullptr; // Back to the run, with the cycles left unreported or the value
    // What an exit calls, with its link and the cycles it counted, to go straight on, for a fixed
    // target and for one in a register: the next block's code, or nothing.
    std::array<const u8*, 2> link_checks{};
    // Where it jumps otherwise, with the same two: on through the JIT's chain(), or to the run.
    const u8* unlinked = nullptr;
    std::function<u64()> new_link{}; // A fresh link cell for an exit, by address
};

// The routines every block runs inside: `enter`, called with the state, the JIT, the block's code
// and, for a guest that has them, the fast-page tables, sets up the frame blocks run in and jumps
// into it; `exit` is where a block's Return or Stop goes, leaving with the value. Written at the
// start of `into` by assemble_function_routines(); offsets from it.
struct Routines {
    std::size_t enter;
    std::size_t exit;
    std::size_t size;
};
Routines assemble_function_routines_x64(std::span<u8> into);
Routines assemble_function_routines_a64(std::span<u8> into);

// Where a back end placed a block.
struct Placed {
    std::size_t size;         // The code's bytes, written at the start of `into`
    std::size_t linked_entry; // Where a block linked from another goes in, past the reset
    // Where each label is in the code, by name, for code that enters a block at one; a label
    // never bound has none.
    std::vector<std::size_t> labels{};
    static constexpr std::size_t no_label = ~std::size_t{0};
};

} // namespace ir
