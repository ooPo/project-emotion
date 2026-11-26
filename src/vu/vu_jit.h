#pragma once

#include "common/types.h"
#include "jit/code_buffer.h"
#include "jit/ir_host.h"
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
    // `settle_at` is the cycle at which Q or P next lands, which each pair checks first. With
    // `code_writes`, the count of writes to the code memory (VectorUnit::code_writes()), a block
    // goes on into the next one's code itself, while the burst has cycles left; see run().
    // With `kick_reading`, VU1's flag that its kick is still reading a packet, a store to data
    // memory lets PATH1 read what's due before it first (VuJitCalls::read_kick).
    VuJit(std::span<u8> data, const u64* settle_at, bool vu1_window = false,
          const u64* code_writes = nullptr, const bool* kick_reading = nullptr);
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
    // With `cycle_limit` and linking, the block goes on into the block block_at() last found at
    // the next PC, if the code memory hasn't been written since, while the cycle is short of the
    // limit, with the budget the caller would then give it: the cycles left. So it runs exactly
    // as the caller's loop of block_at() and run() would.
    u64 run(const Block& block, VuCore* core, VuRegisters* registers, u32 pc, u32 budget,
            u64 cycle_limit = 0);

    // What a block keeps between its pairs outside the state, which compiled code reaches at
    // fixed addresses: where it started, its budget and the pairs run, where its branch goes,
    // and a lower instruction's result waiting for the upper one.
    struct Frame {
        u32 start = 0;
        u32 budget = 0;
        u32 executed = 0;
        u32 next = 0;
        u64 cycle_limit = 0; // Where linking stops; 0 for none
        alignas(16) std::array<u32, 4> deferred{};
    };

private:
    std::unique_ptr<Block> compile(u32 pc, std::span<const u8> code);
    const Block* find_or_compile(u32 pc, std::span<const u8> code);
    void forget();

    std::span<u8> data_;
    bool vu1_window_;
    const u64* settle_at_;
    ir::CodeBuffer buffer_;
    u64 (*enter_)(VuRegisters*, VuCore*, const u8*) = nullptr;
    ir::HostBackend backend_;
    ir::Runtime runtime_{};
    // The frame and the arithmetic's constants, in the code buffer's first page, where compiled
    // code reaches them relative to RIP, kept apart from code it writes so as not to look like
    // code changing.
    Frame* frame_ = nullptr;
    const void* constants_ = nullptr;
    std::unordered_map<u32, std::vector<std::unique_ptr<Block>>> blocks_; // By start
    // By start, a pair at a time: the code of the block block_at() last found there, and the
    // count of code writes then, which a block's end checks before going on into it.
    struct Link {
        const u8* code = nullptr;
        u64 writes = 0;
    };
    static constexpr std::size_t most_pairs = 16 * 1024 / 8;
    const u64* code_writes_;
    const bool* kick_reading_;
    std::array<Link, most_pairs> links_{};
    std::deque<VuUpperOp> upper_ops_; // What compiled upper instructions point at
};
