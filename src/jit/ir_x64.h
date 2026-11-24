#pragma once

#include "common/types.h"
#include "jit/ir.h"

#include <array>
#include <cstddef>
#include <functional>
#include <optional>
#include <vector>

// The IR's x86-64 back end (docs/jit-ir.md), through AsmJit's assembler. Compiled blocks run in
// the frame the guest JIT's trampoline sets up: RBX holds the state, RBP the JIT, R14 the cycles
// already reported, as counted minus R14 is what isn't, and R15 the fast-page tables. A dynamic
// exit leaves its target in R12 for the link check. RSP stays put, with `spill_slots` eight-byte
// slots at its bottom for values that must outlive a call.
namespace ir {

inline constexpr u32 spill_slots = 8;

// What the guest's JIT provides that compiled code goes through.
struct X64Runtime {
    s32 pc_offset; // The guest PC and the next one, in the state, which exits and calls set
    s32 next_pc_offset;
    s32 load_table_offset;  // The fast-page tables: entries of a 32-bit page number, padding, and
    s32 store_table_offset; // a host pointer, 16 bytes each, from R15
    u32 page_bits;
    u32 page_entries;
    const u8* exit;                       // Back to the run, RAX the cycles left unreported
    std::array<const u8*, 2> link_checks; // To go straight on: for a fixed target, and for R12
    const void* chain;                    // The JIT's chain(), for an exit whose link fails
    std::function<u64()> new_link;        // A fresh link cell for an exit, by address
};

struct X64Code {
    std::vector<u8> bytes;
    std::size_t linked_entry; // Where a block linked from another goes in, past R14's reset
};

// The block's code, to be placed at `at`, or nothing if it can't be compiled, as when it needs
// more spill slots than there are.
std::optional<X64Code> compile_x64(const Block& block, const X64Runtime& runtime, const u8* at);

} // namespace ir
