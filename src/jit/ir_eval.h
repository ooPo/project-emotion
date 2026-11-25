#pragma once

#include "common/types.h"
#include "jit/ir.h"

// Runs IR directly, without a back end (docs/jit-ir.md), so that a front end can be held to its
// guest's interpreter on its own, and a back end told apart from it when they disagree. It does
// what compiled code does, except that an exit always goes back to the run rather than straight
// on to the next block, as compiled code does when its link doesn't hold.
namespace ir {

// What a block runs against, as compiled code finds it in its registers.
struct EvalContext {
    u8* state;
    void* jit;
    const u8* fast_pages; // The tables, as X64Runtime describes them
    s32 pc_offset;
    s32 next_pc_offset;
    s32 load_table_offset;
    s32 store_table_offset;
    u32 page_bits;
    u32 page_entries;
};

// Runs `block`, and returns the cycles it counted that the run hasn't been told of, or the value
// a Return gives. Calls are made
// as the back ends make them, so each callee must take up to six integer or pointer arguments and
// return an integer, or nothing where `size` is 0.
u64 evaluate(const Block& block, const EvalContext& context);

} // namespace ir
