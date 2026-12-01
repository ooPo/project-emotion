#pragma once

#include "bus/bus.h"
#include "ee/ee_engine.h"
#include "ee/ee_interpreter.h"
#include "jit/code_buffer.h"
#include "jit/ir_eval.h"
#include "jit/ir_host.h"
#include "vu/vector_unit.h"

#include <array>
#include <bitset>
#include <cstddef>
#include <cstdlib>
#include <deque>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

// Compiles EE code a block at a time, through the IR (docs/jit-ir.md) to x86-64. The integer
// instructions that most code is made of, and branches, become native code. The rest, such as
// loads, stores and the coprocessors, go to the interpreter one at a time. Guest time and state
// stay exactly as the interpreter would leave them, so the two engines give the same frames, and
// the interpreter can stand in wherever a block can't run.
class EeJit final : public EeEngine {
public:
    explicit EeJit(Bus& bus, VectorUnits* vector_units = nullptr);
    ~EeJit() override;

    // Charges one cycle an instruction, as the interpreter does without timing, rather than each
    // block's costs, so that tests can hold the two to the same results at every point.
    // Runs each block's IR without a back end (docs/jit-ir.md), for tests, every exit going back
    // to run().
    void evaluate_ir(bool evaluate) {
        evaluate_ir_ = evaluate;
        forget_code();
    }

    void use_unit_costs(bool unit) {
        unit_costs_ = unit;
        forget_code();
    }

    EeJit(const EeJit&) = delete;
    EeJit& operator=(const EeJit&) = delete;

    u64 run(EeState& state, u64 max_cycles) override;
    u64 take_elapsed_cycles() override { return interpreter_.take_elapsed_cycles(); }
    u64 elapsed_cycles() const override { return interpreter_.elapsed_cycles(); }
    void set_remaining_cycles(u64 cycles) override { interpreter_.set_remaining_cycles(cycles); }
    void set_may_pass(u64 cycles) override { may_pass_ = cycles; }
    void set_breakpoint(u32 address, Breakpoint action) override {
        interpreter_.set_breakpoint(address, std::move(action));
    }
    void forget_code() override;
    bool ended_idle() const override { return interpreter_.ended_idle(); }
    void follow_call_polls(bool follow) override { interpreter_.follow_call_polls(follow); }
    void skip_spinning_threads(bool skip) override { interpreter_.skip_spinning_threads(skip); }
    void compile_fpu_branches(bool compile) override {
        fpu_branches_ = compile;
        forget_code();
    }
    void watch_remote_reads(ReadCount count) override {
        interpreter_.watch_remote_reads(std::move(count));
    }
    bool idle_polls_another_domain() const override {
        return interpreter_.idle_polls_another_domain();
    }
    u64 idle_changes_at() const override { return interpreter_.idle_changes_at(); }
    u64 skipped_cycles() const override { return interpreter_.skipped_cycles(); }
    void serialize(StateArchive& archive) override { interpreter_.serialize(archive); }
    Counts counts() const override;

    // Whether the run has the `left` cycles a block still costs, after a call out.
    bool has_rest(u32 left);
    // Lets the run pass its target to have `cycles` more, if it may; see EeEngine::set_may_pass().
    void pass(u64 cycles);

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
        // block's way in past its start, which keeps the cycles carried, its length and cycles,
        // and the link epoch it was found in. Null while the exit must call chain().
        const u8* entry = nullptr;
        u64 epoch = 0;
        u32 length = 0;
        u32 cycles = 0;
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
        const u8* linked = nullptr;            // Where a block linked from another goes in
        std::unique_ptr<const ir::Block> ir{}; // To evaluate rather than run, for tests
        u32 cycles = 0;                        // What it charges, at most, by its costs
        u8 end = 0;                            // Why it ends: an End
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
    const Block* compile(u32 virtual_start, u32 physical_start);
    std::unique_ptr<Block> build(u32 virtual_start, u32 physical_start, u32 most);
    const Block* shorter_block(const Block& block, u64 cycles);
    void write_trampoline();
    ir::EvalContext eval_context(EeState& state);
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
    bool unit_costs_ = false;
    bool evaluate_ir_ = false;
    bool fpu_branches_ = false;
    ir::HostBackend ir_backend_;
    std::optional<ir::Runtime> ir_runtime_; // Once the trampoline is written
    u64 may_pass_ = 0;    // How far the run may go past its budget; see EeEngine::set_may_pass()
    bool passed_ = false; // It went past to finish a block, and stops after it

    ir::CodeBuffer code_;
    u64 (*enter_)(EeState*, EeJit*, const u8*, FastPages*) = nullptr;
    const u8* exit_ = nullptr;
    std::array<const u8*, 2> link_checks_{}; // For a fixed target, and for one in R12
    const u8* unlinked_ = nullptr;           // Where the IR's exits go when their link doesn't hold

    std::unordered_map<u32, std::unique_ptr<Block>> blocks_;
    std::deque<VuFields> macro_fields_; // Fields compiled macro instructions point at
    std::deque<ChainLink> chain_links_; // Cells that compiled exits point at
    std::unordered_map<u32, CodePage> code_pages_;
    std::array<Recent, recent_blocks> recent_;
    u64 forgotten_ = 0; // Counts pages forgotten, so a block can tell its own page went

    // Why instructions ran in the interpreter instead of a block, and how much ran in blocks.
    enum class Fallback { DelaySlot, Interrupt, PollLoop, NoBlock, SliceEnd, Compare, Other };
    std::array<u64, 7> fallbacks_{};
    Fallback fallback_reason(const EeState& state, const Block* block, bool cut_short) const;
    u64 blocks_compiled_ = 0;
    u64 blocks_run_ = 0;
    u64 blocks_chained_ = 0;
    // Whether links count the blocks they run and their instructions, which costs about 2%:
    // with PS2EMU_JIT_COUNTS set, as scripts/profile-scenes sets it.
    bool counting_links_ = std::getenv("PS2EMU_JIT_COUNTS") != nullptr;
    u64 blocks_linked_ = 0; // Run by an exit going straight on, which counts no more of them

    // Changes whenever something a link depends on and blocks can't change themselves has: the
    // translation's context, the TLB, forgotten code, tracing or breakpoints. Blocks only ever
    // see it change from outside, so a link made in this epoch holds while it's current. It's
    // the context under a generation that counts the rest, so it comes back with the context.
    u64 link_generation_ = 1;
    u64 link_epoch_ = link_generation_ << 16;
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
