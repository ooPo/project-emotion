#pragma once

#include "common/types.h"
#include "vu/vu_arithmetic.h"

#include <cstddef>
#include <deque>
#include <memory>
#include <span>
#include <unordered_map>
#include <vector>

class VuCore;
namespace x64 {
class Emitter;
}
struct VuRegisters;

// Compiles a vector unit's microprograms to x86-64, a block of instruction pairs at a time. A
// block runs straight through, or ends with a branch and its delay slot; one that branches back
// to its own start goes round again while a whole pass fits. XGKICK and the E bit end a block
// before them, and the interpreter runs them. Each pair keeps what
// VuCore::step() does: the upper instruction sees Q from before the lower one's division, a
// lower instruction's float result lands after the upper one unless that writes the same
// register, and the I bit loads I.
class VuJit {
public:
    // `data` is the unit's data memory, for loads and stores to go straight to, or empty to
    // leave them to the interpreter, as VU0's must be.
    // `settle_at` is the cycle at which Q or P next lands, which each pair checks first.
    VuJit(std::span<u8> data, const u64* settle_at);
    ~VuJit();

    VuJit(const VuJit&) = delete;
    VuJit& operator=(const VuJit&) = delete;

    // Runs from `pc`, which needn't be inside the code memory, as many passes as fit `budget`
    // pairs, and returns the pairs run in the high half and the next PC in the low.
    // Runs from `pc`, returning the next PC, with the pairs run above it. `budget` is the cycles
    // left in the burst: a block stops before the next pair once they've run out, as stepping
    // would, and may run none, before a branch the burst mightn't fit with its delay slot.
    using Code = u64 (*)(VuCore* core, VuRegisters* registers, u32 pc, u32 budget);

    struct Block {
        u32 pc;
        u32 pairs;
        std::vector<u8> words; // What it was compiled from, which must still be there
        Code code;
    };

    // The block that starts at byte address `pc` of `code`, compiled now if need be, or nothing
    // if the pair there can't start one.
    const Block* block_at(u32 pc, std::span<const u8> code);

private:
    std::unique_ptr<Block> compile(u32 pc, std::span<const u8> code);
    void forget();

    bool compile_timed(x64::Emitter& e, u32 raw, u32 next_pc);

    std::span<u8> data_;
    const u64* settle_at_;
    std::span<u8> buffer_;
    std::size_t used_ = 0;
    std::unordered_map<u32, std::unique_ptr<Block>> blocks_;
    std::deque<VuUpperOp> upper_ops_; // What compiled upper instructions point at
};
