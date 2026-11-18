#pragma once

#include "bus/bus.h"
#include "ee/ee_engine.h"
#include "ee/ee_interpreter.h"
#include "vu/vector_unit.h"

#include <array>
#include <bitset>
#include <cstddef>
#include <deque>
#include <memory>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

// Compiles EE code to x86-64, a block at a time. The integer instructions that most code is made
// of, and branches, become native code. The rest, such as loads, stores and the coprocessors, go
// to the interpreter one at a time. Guest time and state stay exactly as the interpreter would
// leave them, so the two engines give the same frames, and the interpreter can stand in wherever
// a block can't run.
class EeJit final : public EeEngine {
public:
    explicit EeJit(Bus& bus, VectorUnits* vector_units = nullptr);
    ~EeJit() override;

    EeJit(const EeJit&) = delete;
    EeJit& operator=(const EeJit&) = delete;

    u64 run(EeState& state, u64 max_cycles) override;
    u64 take_elapsed_cycles() override { return interpreter_.take_elapsed_cycles(); }
    void set_remaining_cycles(u64 cycles) override { interpreter_.set_remaining_cycles(cycles); }
    void set_breakpoint(u32 address, Breakpoint action) override {
        interpreter_.set_breakpoint(address, std::move(action));
    }
    void forget_code() override;
    bool ended_idle() const override { return interpreter_.ended_idle(); }
    void watch_remote_reads(ReadCount count) override {
        interpreter_.watch_remote_reads(std::move(count));
    }
    bool idle_polls_another_domain() const override {
        return interpreter_.idle_polls_another_domain();
    }
    u64 skipped_cycles() const override { return interpreter_.skipped_cycles(); }
    void serialize(StateArchive& archive) override { interpreter_.serialize(archive); }
    Counts counts() const override;

    // Charges by ee_timing.h, as the interpreter does with use_timing(). Takes effect for code
    // compiled after it, so it's set before running.
    void use_timing(bool timed) {
        timed_ = timed;
        interpreter_.use_timing(timed);
        forget_code();
    }

    // With timing, for a compiled instruction: issues it, and retires it once it has run.
    // `fetch` is the physical address it came from, with bit 31 set if through the instruction
    // cache; `taken` is whether a branch was taken, or 2 to leave that as it is. Retiring says
    // whether the block may go on.
    void timed_issue(EeState& state, const ee_timing::Decoded& decoded, u32 address, u32 fetch) {
        interpreter_.timed_issue(state, address, decoded, fetch & 0x7FFFFFFF,
                                 (fetch & 0x80000000) != 0);
    }
    bool timed_retire(EeState& state, u32 address, u32 flow, u32 taken) {
        if (taken < 2) {
            state.timing.taken = taken != 0;
        }
        return interpreter_.timed_retire(state, address, static_cast<ee_timing::Flow>(flow));
    }
    // A load or store the fast path made: issues it, charges the data cache for it if `data`
    // has bit 31 set, at the physical address in its low 29 bits, and retires it with the flow
    // in bits 29 and 30.
    bool timed_memory(EeState& state, const ee_timing::Decoded& decoded, u32 address, u32 fetch,
                      u32 data) {
        timed_issue(state, decoded, address, fetch);
        if ((data & 0x80000000) != 0) {
            ee_timing::State& t = state.timing;
            state.stall += t.data(ee_timing::Memory::Cached, data & 0x1FFFFFFF, !decoded.load,
                                  0, 0, t.issued_at + (state.stall - t.stall_at_issue));
        }
        return interpreter_.timed_retire(state, address,
                                         static_cast<ee_timing::Flow>((data >> 29) & 3));
    }

    // Retires the instruction before `address`, which went straight on to it, and issues the
    // next if the block may go on.
    bool timed_next(EeState& state, const ee_timing::Decoded& decoded, u32 address, u32 fetch) {
        if (!interpreter_.timed_retire(state, address - 4, ee_timing::Flow::Sequential)) {
            return false;
        }
        timed_issue(state, decoded, address, fetch);
        return true;
    }

    // Counts an instruction a block calls out for, by instruction.
    void count_call(u64 raw_and_op) { ++called_[raw_and_op >> 32]; }

    // Runs one instruction through the interpreter, for a block. Returns whether the block may
    // carry on.
    bool run_in_interpreter(EeState& state, u64 raw_and_op, u32 address, u32 pending,
                            u32 left_and_delay);

    // The same, for a COP2 macro instruction, which runs in VU0 without the interpreter when it
    // can.
    bool run_macro(EeState& state, u64 raw_and_op, u32 address, u32 pending, u32 left_and_delay);

    // The same, for a load or store, which also remembers its page if it's plain memory.
    bool run_memory_access(EeState& state, u64 raw_and_op, u32 address, u32 pending,
                           u32 left_and_delay);

    // Pages known to be plain memory, by virtual page, for loads and for stores. A compiled access
    // whose page is here goes straight to host memory.
    struct FastPage {
        u32 page = no_page;
        u32 unused = 0;
        u8* host = nullptr;
    };
    static constexpr u32 no_page = 0xFFFFFFFF;
    static constexpr u32 no_pc = 1; // No instruction is at an odd address
    static constexpr std::size_t fast_page_entries = 4096;
    struct FastPages {
        std::array<FastPage, fast_page_entries> load;
        std::array<FastPage, fast_page_entries> store;
    };

    // Where one of a block's exits last led, so the next block can follow without going back to
    // run(). It holds while the address, translation and compiled code are the same.
    struct Block;
    struct ChainLink {
        u32 pc = no_pc;
        u32 context = 0;
        u32 tlb = 0;
        u64 forgotten = 0;
        const Block* block = nullptr;

        // What the exit's code checks to go straight on, without calling chain(): the next
        // block's way in past its start, which keeps the cycles carried, its length, and the
        // link epoch it was found in. Null while the exit must call chain().
        const u8* entry = nullptr;
        u64 epoch = 0;
        u32 length = 0;
    };
    struct ChainTarget {
        const u8* code; // Null to return to run()
        FastPages* pages;
    };

    // Called by a block as it leaves with `unreported` cycles: reports them, and if run() would
    // go straight on into another block, returns it, so that the block can jump there. Otherwise
    // run() carries on as it would have.
    ChainTarget chain(EeState& state, u32 unreported, ChainLink& link);

    struct Block {
        u32 virtual_start;
        u32 physical_start;
        u32 length; // Instructions, at most, including a final delay slot
        const u8* code;
        const u8* linked = nullptr; // Where a block linked from another goes in
        bool cached = true;         // Whether its code is fetched through the instruction cache
        u8 end = 0;     // Why it ends: an End
        u16 end_op = 0; // The instruction it ends with, for a branch or one that ends blocks

        // The same start compiled to 1, 2, 4, 8, 16 and 32 instructions at most, made when a
        // slice has too few cycles left for the whole block.
        mutable std::array<std::unique_ptr<Block>, 6> shorter{};
    };

private:
    // What's known about a page of guest memory that holds compiled code.
    struct CodePage {
        std::bitset<1024> words;         // Each word that some block was compiled from
        std::vector<u32> virtual_starts; // The blocks compiled from it
    };

    // A block found lately, with the translation it was found under: while that holds, the block
    // can run without translating its address again.
    struct Recent {
        u32 pc = no_pc;
        const Block* block = nullptr;
        u32 context = 0;
        u32 tlb = 0;
    };

    static constexpr std::size_t recent_blocks = 4096;
    static constexpr u32 longest_block = 64;

    const Block* find_block(EeState& state, bool may_compile = true);
    const Block* compile(u32 virtual_start, u32 physical_start, bool cached);
    std::unique_ptr<Block> build(u32 virtual_start, u32 physical_start, u32 most, bool cached);
    const Block* shorter_block(const Block& block, u64 cycles);
    void write_trampoline();
    void register_unwind_info();
    void watched_write(u32 address, unsigned bytes);
    void forget_page(u32 page);
    void forget_recent();
    bool compare_due(const EeState& state, u32 length) const;
    void choose_fast_pages(EeState& state);
    static u32 translation_context(const EeState& state);
    void clear_fast_pages();
    void remember_page(EeState& state, u32 address, bool store);

    Bus& bus_;
    VectorUnits* vector_units_;
    EeInterpreter interpreter_;
    bool timed_ = false;

    std::span<u8> code_;
    std::size_t code_used_ = 0;
    std::size_t blocks_start_ = 0;
    u64 (*enter_)(EeState*, EeJit*, const u8*, FastPages*) = nullptr;
    const u8* exit_ = nullptr;
    std::array<const u8*, 2> link_checks_{}; // For a fixed target, and for one in R12
    std::vector<u8> unwind_info_;

    std::unordered_map<u32, std::unique_ptr<Block>> blocks_;
    std::deque<VuFields> macro_fields_; // Fields compiled macro instructions point at
    std::deque<ee_timing::Decoded> timed_decoded_; // What compiled instructions issue, with timing
    std::deque<ChainLink> chain_links_; // Cells that compiled exits point at
    std::unordered_map<u32, CodePage> code_pages_;
    std::array<Recent, recent_blocks> recent_;
    u64 forgotten_ = 0; // Counts pages forgotten, so a block can tell its own page went

    // Why instructions ran in the interpreter instead of a block, and how much ran in blocks.
    enum class Fallback { DelaySlot, Interrupt, PollLoop, NoBlock, SliceEnd, Compare, Other };
    std::array<u64, 7> fallbacks_{};
    Fallback fallback_reason(const EeState& state, const Block* block, bool cut_short) const;
    u64 blocks_run_ = 0;
    u64 blocks_chained_ = 0;
    u64 blocks_linked_ = 0; // Run by an exit going straight on, which counts no more of them

    // Changes whenever something a link depends on and blocks can't change themselves has: the
    // translation, the TLB, forgotten code, tracing or breakpoints. Blocks only ever see it
    // change from outside, so a link made in this epoch holds until it moves on.
    u64 link_epoch_ = 1;
    struct LinkKey {
        u32 context = 0;
        u32 tlb = 0;
        u64 forgotten = 0;
        bool unlinked = false; // Tracing or a breakpoint, which take every step through chain()
        bool operator==(const LinkKey&) const = default;
    };
    LinkKey link_key_;
    void check_link_epoch(const EeState& state);
    u64 instructions_in_blocks_ = 0;

    // Instructions a block handed to the interpreter, or memory accesses it took the slow way,
    // by instruction, which shows what's worth compiling next.
#define X(op, name) +1
    static constexpr std::size_t op_count = 0 EE_OPS(X);
#undef X
    std::array<u64, op_count> called_{};
    std::array<u64, op_count> slow_memory_{};
    mutable std::deque<std::string> count_names_;

    // What ended each block run, which says how much longer blocks could be.
    enum class End : u8 {
        Branch,      // A branch, with its delay slot
        BranchAlone, // A branch whose delay slot can't run in a block, which ends before it
        Last,        // An instruction that may change the flow, the mode or the translation
        Page,        // The end of the page
        Longest,     // The longest block, or a shorter one for the slice's end
        Empty,       // Nothing it could run
    };
    std::array<u64, 6> ends_{};
    std::array<u64, op_count> ended_by_{};
    void count_end(const Block& block) {
        ++ends_[block.end];
        if (block.end == static_cast<u8>(End::Branch) || block.end == static_cast<u8>(End::Last) ||
            block.end == static_cast<u8>(End::BranchAlone)) {
            ++ended_by_[block.end_op];
        }
    }

    // Tables hold for one state, mode, ASID and TLB. Code moves between a few modes all the time,
    // as interrupts come and go, so each recent one keeps tables of its own.
    struct FastPagesFor {
        std::unique_ptr<FastPages> pages = std::make_unique<FastPages>();
        const EeState* state = nullptr;
        u32 context = 0;
        u32 tlb = 0;
        u64 last_used = 0;
    };
    std::array<FastPagesFor, 4> fast_pages_sets_;
    FastPages* fast_pages_ = fast_pages_sets_[0].pages.get();
    FastPagesFor* fast_pages_for_ = nullptr;
    u64 fast_pages_uses_ = 0;
};
