#pragma once

#include "common/types.h"
#include "jit/ir_a64.h"
#include "jit/ir_x64.h"
#include "vu/vu_arithmetic.h"

#include <array>
#include <cstddef>
#include <deque>
#include <memory>
#include <span>
#include <unordered_map>
#include <vector>

class VuCore;
struct VuRegisters;

// Compiles a vector unit's microprograms, a block of instruction pairs at a time, through the
// JIT's IR (docs/jit-ir.md). A block runs straight through, or ends with a branch and its delay
// slot; one that branches back to its own start goes round again while a whole pass fits. XGKICK
// and the E bit end a block before them, and the interpreter runs them. Each pair keeps what
// VuCore::step() does: the upper instruction sees Q from before the lower one's division, a
// lower instruction's float result lands after the upper one unless that writes the same
// register, and the I bit loads I.
class VuJit {
public:
    // `data` is the unit's data memory, for loads and stores to go straight to. With
    // `vu1_window`, it's VU0's, where quadwords 0x400 to 0x43F are VU1's registers instead, so
    // accesses there go through the interpreter's way.
    // `settle_at` is the cycle at which Q or P next lands, which each pair checks first.
    VuJit(std::span<u8> data, const u64* settle_at, bool vu1_window = false);
    ~VuJit();

    VuJit(const VuJit&) = delete;
    VuJit& operator=(const VuJit&) = delete;

    struct Block {
        u32 pc;
        u32 pairs;
        std::vector<u8> words; // What it was compiled from, which must still be there
        const u8* code;
    };

    // The block that starts at byte address `pc` of `code`, compiled now if need be, or nothing
    // if the pair there can't start one.
    const Block* block_at(u32 pc, std::span<const u8> code);

    // Runs `block` from `pc`, which needn't be inside the code memory, as many passes as fit
    // `budget` pairs, and returns the pairs run in the high half and the next PC in the low.
    u64 run(const Block& block, VuCore* core, VuRegisters* registers, u32 pc, u32 budget);

    // What a block keeps between its pairs outside the state, which compiled code reaches at
    // fixed addresses: where it started, its budget and the pairs run, where its branch goes,
    // and a lower instruction's result waiting for the upper one.
    struct Frame {
        u32 start = 0;
        u32 budget = 0;
        u32 executed = 0;
        u32 next = 0;
        alignas(16) std::array<u32, 4> deferred{};
    };

private:
    std::unique_ptr<Block> compile(u32 pc, std::span<const u8> code);
    void forget();

    std::span<u8> data_;
    bool vu1_window_;
    const u64* settle_at_;
    std::span<u8> buffer_;
    std::size_t routines_size_ = 0;
    std::size_t used_ = 0;
    u64 (*enter_)(VuRegisters*, VuCore*, const u8*) = nullptr;
#if defined(__aarch64__)
    ir::A64Backend backend_;
#else
    ir::X64Backend backend_;
#endif
    ir::X64Runtime runtime_{};
    // The frame and the arithmetic's constants, in the code buffer's first page, where compiled
    // code reaches them relative to RIP, kept apart from code it writes so as not to look like
    // code changing.
    Frame* frame_ = nullptr;
    const void* constants_ = nullptr;
    std::unordered_map<u32, std::vector<std::unique_ptr<Block>>> blocks_; // By start
    std::deque<VuUpperOp> upper_ops_; // What compiled upper instructions point at
};
