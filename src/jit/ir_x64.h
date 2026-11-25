#pragma once

#include "common/types.h"
#include "jit/ir.h"

#include <array>
#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <vector>

// The IR's x86-64 back end (docs/jit-ir.md), through AsmJit's assembler. Compiled blocks run in
// the frame the guest JIT's trampoline sets up: RBX holds the state, RBP the JIT, R14 the cycles
// already reported, as counted minus R14 is what isn't, and R15 the fast-page tables. A dynamic
// exit leaves its target in R12 for the link check. RSP stays put, with `spill_slots` eight-byte
// slots at its bottom for values that must outlive a call, and `vector_slots` sixteen-byte ones
// above them for vectors.
namespace ir {

inline constexpr u32 spill_slots = 16;
// And sixteen-byte ones for vectors above them, and the room both take.
inline constexpr u32 vector_slots = 16;
inline constexpr u32 frame_bytes = spill_slots * 8 + vector_slots * 16;

// What the guest's JIT provides that compiled code goes through.
struct X64Runtime {
    s32 pc_offset; // The guest PC and the next one, in the state, which exits and calls set
    s32 next_pc_offset;
    s32 load_table_offset;  // The fast-page tables: entries of a 32-bit page number, padding, and
    s32 store_table_offset; // a host pointer, 16 bytes each, from R15
    u32 page_bits;
    u32 page_entries;
    const u8* exit; // Back to the run, RAX the cycles left unreported
    // What an exit calls, with its link in RCX and the cycles it counted in EDX, to go straight
    // on, for a fixed target and for one in R12: the next block's code in RAX, or nothing.
    std::array<const u8*, 2> link_checks;
    // Where it jumps otherwise, with the same two: on through the JIT's chain(), or to the run.
    const u8* unlinked;
    std::function<u64()> new_link; // A fresh link cell for an exit, by address
};

// Compiles blocks, keeping AsmJit's buffers from one to the next.
class X64Backend {
public:
    X64Backend();
    ~X64Backend();
    X64Backend(const X64Backend&) = delete;
    X64Backend& operator=(const X64Backend&) = delete;

    struct Placed {
        std::size_t size;         // The code's bytes, written at the start of `into`
        std::size_t linked_entry; // Where a block linked from another goes in, past R14's reset
    };
    // The block's code, written into `into`, where it runs, or nothing if it can't be compiled,
    // as when it needs more spill slots than there are or more room than `into` has.
    std::optional<Placed> compile(const Block& block, const X64Runtime& runtime,
                                  std::span<u8> into);

private:
    struct Buffers;
    std::unique_ptr<Buffers> buffers_;
};

} // namespace ir
