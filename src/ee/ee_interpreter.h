#pragma once

#include "bus/bus.h"
#include "ee/ee_decoder.h"
#include "ee/ee_engine.h"
#include "ee/ee_mmu.h"
#include "ee/ee_poll_skip.h"
#include "ee/ee_spinning_thread.h"
#include "ee/ee_timing.h"
#include "vu/vector_unit.h"

#include <array>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <unordered_map>
#include <vector>

// Thrown for guest behaviour the emulator can't handle yet, such as a valid instruction it doesn't
// have. It ends the run with a message, rather than letting the guest continue incorrectly.
class EeFault : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

// Executes one instruction at a time. Every instruction costs one cycle and its measured waits,
// unless it's asked to charge by ee_timing.h's caches, dual issue and latencies as well.
class EeInterpreter final : public EeEngine {
public:
    // COP2 instructions need `vector_units`, and stop with a fault without them.
    explicit EeInterpreter(Bus& bus, VectorUnits* vector_units = nullptr)
        : bus_{bus}, vector_units_{vector_units} {}

    // Called before each instruction with its address and word, for tracing.
    using TraceHook = std::function<void(const EeState&, u32 address, u32 raw)>;

    void set_trace_hook(TraceHook hook) { trace_hook_ = std::move(hook); }

    // The longest loop of nothing but NOPs whose taken branch skips the rest of the slice, in
    // bytes from the branch back to its target. A JIT ends a block at such a branch, to let the
    // interpreter take it.
    static constexpr u32 longest_idle_loop = 64;
    // The smallest page the TLB maps, which the fast paths remember translations by.
    static constexpr u32 page_bits = 12;

    // Charges by ee_timing.h. Only run() and step() do: not the calls a JIT makes.
    void use_timing(bool timed) { timed_ = timed; }

    // Skips loops that poll a status register, a shortcut of the playable emulator's that the
    // reference doesn't take (docs/layers.md). Off unless asked for.
    void skip_poll_loops(bool skip) {
        poll_skip_ = skip ? std::make_unique<EePollSkip>(bus_) : nullptr;
        if (poll_skip_ && remote_reads_) {
            poll_skip_->watch_remote_reads(remote_reads_);
        }
        if (poll_skip_) {
            poll_skip_->follow_calls(follow_call_polls_);
        }
    }
    void follow_call_polls(bool follow) override {
        follow_call_polls_ = follow;
        if (poll_skip_) {
            poll_skip_->follow_calls(follow);
        }
    }
    void skip_spinning_threads(bool skip) override { skip_spinning_ = skip; }

    u64 run(EeState& state, u64 max_cycles) override;
    bool ended_idle() const override { return ended_idle_; }
    void watch_remote_reads(ReadCount count) override {
        remote_reads_ = std::move(count);
        if (poll_skip_) {
            poll_skip_->watch_remote_reads(remote_reads_);
        }
    }
    bool idle_polls_another_domain() const override {
        return poll_skip_ && poll_skip_->polled_remote();
    }
    u64 idle_changes_at() const override { return poll_skip_ ? poll_skip_->wake_at() : ~u64{0}; }
    u64 skipped_cycles() const override { return skipped_cycles_; }
    // Starts a run whose budget is set, as run() does: nothing skipped yet. Returns whether a poll
    // loop skipped all of it at once.
    bool start_run(EeState& state) {
        ended_idle_ = false;
        skipped_cycles_ = 0;
        return poll_skip_ && poll_skip_->start_run(*this, state, !trace_hook_ && !breakpoint_);
    }
    // Ends the run idle: what's left of its budget is spent at once, all but `run` of it skipped.
    void skip_rest(u64 run) {
        skipped_cycles_ = remaining_cycles_ - run;
        elapsed_cycles_ += remaining_cycles_;
        remaining_cycles_ = 0;
        ended_idle_ = true;
    }
    // The cycles a load from outside the scratchpad waits beyond its own, by where it went.
    // `accelerated_line` is the uncached-accelerated buffer's line, which it moves on.
    u32 load_wait(const EeTranslation& target, u32& accelerated_line) const;

    // For a JIT, which runs most code itself and hands the rest over. These keep the same counts
    // and state that run() and step() would.

    // Counts cycles already spent, as step() does before each instruction.
    void spend(EeState& state, u32 cycles);
    // Spends as much of the last instruction's wait as the run has left, as run() does before
    // each instruction.
    void spend_stall(EeState& state);
    // Runs an instruction that step() has already fetched and counted, with `state.pc` and
    // `state.next_pc` already moved past it. A guest exception is taken as step() takes it.
    // Returns whether it finished without one.
    bool execute_fetched(EeState& state, EeOp op, EeInstruction in, u32 address,
                         bool in_delay_slot);
    // Runs one whole instruction, as run() does.
    void step_counted(EeState& state) {
        if (!timed_) {
            --remaining_cycles_;
            ++elapsed_cycles_;
        }
        step(state);
    }
    u64 remaining_cycles() const { return remaining_cycles_; }
    // Where an instruction would be fetched from, or nothing if fetching it would fault.
    std::optional<EeTranslation> fetch_translation(EeState& state, u32 address);
    // Where a load or store would go, or nothing if it would fault. Only call it for an address
    // that was just reached without a fault, since a failed translation records the fault.
    std::optional<EeTranslation> data_translation(EeState& state, u32 address, EeAccess access);
    bool tracing() const { return trace_hook_ != nullptr; }
    // Whether a poll loop is under way, which the interpreter must finish, as only it skips them.
    bool poll_armed() const { return poll_skip_ && poll_skip_->armed(); }
    // Whether a breakpoint is waiting from `start` up to `end`.
    bool has_breakpoint() const { return breakpoint_ != nullptr; }
    // Where run() keeps the cycles it has left, which a JIT's compiled code checks.
    const u64* remaining_cycles_address() const { return &remaining_cycles_; }
    bool breakpoint_between(u32 start, u32 end) const {
        return breakpoint_ && breakpoint_address_ >= start && breakpoint_address_ < end;
    }
    u64 take_elapsed_cycles() override;
    u64 elapsed_cycles() const override { return elapsed_cycles_; }
    // A state saved with poll skipping loads without it, and the other way round.
    void serialize(StateArchive& archive) override {
        if (poll_skip_) {
            poll_skip_->serialize(archive);
        } else {
            EePollSkip::serialize_none(archive);
        }
    }

    Counts counts() const override {
        Counts counts{{"idle loops skipped", idle_skips_},
                      {"spinning threads stopped", spinning_stops_}};
        if (poll_skip_) {
            std::ranges::copy(poll_skip_->counts(), std::back_inserter(counts));
        }
        return counts;
    }
    void set_remaining_cycles(u64 cycles) override { remaining_cycles_ = cycles; }
    void set_breakpoint(u32 address, Breakpoint action) override {
        breakpoint_address_ = address;
        breakpoint_ = std::move(action);
    }

private:
    void step(EeState& state);
    void execute(EeState& state, EeOp op, EeInstruction in, u32 address);
    // With timing, issues a fetched instruction: spends its first cycle unless it pairs with the
    // one before, and puts what it waits to issue into state.stall.
    void issue(EeState& state, u32 address, const ee_timing::Decoded& decoded);
    // Then, once it has run, records when its result is ready.
    void retire(EeState& state, const ee_timing::Decoded& decoded, u32 address, bool in_delay_slot);

    EeTranslation translate(EeState& state, u32 address, EeAccess access);

    // An instruction as fetched: its word, and its decoding for execution and for the timing.
    struct DecodedWord {
        u32 raw = 0;
        bool valid = false;
        EeOp op{};
        ee_timing::Decoded timing;
    };
    // Fetches the instruction at `address`, as a load of its word would, but decoding each word of
    // memory once rather than each time it runs (see fetch_page_).
    const DecodedWord& fetch(EeState& state, u32 address);
    void skip_idle_loop(EeState& state, u32 branch_address);
    void skip_poll_loop(EeState& state, u32 branch_address) {
        if (poll_skip_) {
            poll_skip_->branched(*this, state, branch_address);
        }
    }

    template <class T> T load(EeState& state, u32 address, EeAccess access = EeAccess::Load);
    // What kind of memory an access reaches, for the timing.
    ee_timing::Memory memory_kind(const EeTranslation& target) const;
    // Without the full timing, waits as ee_timing.h would for HI and LO and the multiplier pipes,
    // before an instruction that uses them, `raw`, runs.
    void wait_for_multiplier(EeState& state, u32 raw);
    template <class T> void store(EeState& state, u32 address, T value);

    void load_left(EeState& state, EeInstruction in, u32 address, bool doubleword);
    void load_right(EeState& state, EeInstruction in, u32 address, bool doubleword);
    void store_left(EeState& state, EeInstruction in, u32 address, bool doubleword);
    void store_right(EeState& state, EeInstruction in, u32 address, bool doubleword);

    VectorUnits& cop2(EeState& state, u32 address);

    Bus& bus_;
    VectorUnits* vector_units_;
    bool timed_ = false;
    // Where the last fetch went, physically, and whether through the instruction cache, for the
    // timing.
    u32 fetch_address_ = 0;
    bool fetch_cached_ = false;
    bool cached_fetch(const EeTranslation& target) const;
    TraceHook trace_hook_;
    Breakpoint breakpoint_;
    // A load whose value the data breakpoint was waiting for has been made: the exception comes
    // before the instruction that follows this many more.
    bool value_hit_ = false;
    u32 value_hit_after_ = 0;
    // Takes the second-level exception for a breakpoint, charging what an exception costs.
    void take_breakpoint(EeState& state, u32 address, bool in_delay_slot, u32 hit);
    // Whether the data breakpoint stops this load or store before it's made. `value_after`
    // comes back set for a load whose value has to be looked at once it's loaded.
    // `debug` is the registers the breakpoint is in.
    bool data_breakpoint(const EeState& state, const std::array<u32, 8>& debug, EeOp op,
                         EeInstruction in, bool& value_after) const;
    u32 breakpoint_address_ = 0;
    u64 elapsed_cycles_ = 0;
    u64 remaining_cycles_ = 0;
    bool ended_idle_ = false;
    u32 fetch_tlb_hint_ = 0;

    // Only in the playable emulator. On the heap rather than in an optional, whose emplace GCC
    // misreads as destroying a map that was never made.
    std::unique_ptr<EePollSkip> poll_skip_;
    ReadCount remote_reads_;
    u64 skipped_cycles_ = 0;
    u64 idle_skips_ = 0;
    bool follow_call_polls_ = false;
    bool skip_spinning_ = false;
    EeSpinningThread spinning_; // Not saved: after a load, a thread is seen to spin afresh
    u64 spinning_stops_ = 0;
    bool stop_spinning_thread(EeState& state, EeOp op, u32 address, bool in_delay_slot);
    u32 executing_ = 0; // The address of the running instruction
    u32 data_tlb_hint_ = 0;

    // Recent answers for each kind of access, by page, since most translations repeat. An answer
    // holds for its page while nothing it depends on changes: the processor's mode, the ASID and
    // the TLB. Code that moves between many pages, such as an emulator's, needs more than one.
    struct TranslatedPage {
        u32 page = no_page;
        u32 context = 0;
        u32 tlb_generation = 0;
        u32 frame = 0;
        bool scratchpad = false;
        EeCacheMode cache = EeCacheMode::Cached;
    };

    static constexpr u32 no_page = 0xFFFFFFFF;

    static constexpr std::size_t remembered_pages = 256;

    std::array<std::array<TranslatedPage, remembered_pages>, 3> translated_pages_;

    // The page the last fetch came from: while its translation holds, a fetch within it reads host
    // memory directly. Each word's decoding is kept by physical page, beside the word it was
    // decoded from, and used while memory still holds that word, so nothing need watch writes.
    // Only plain memory is kept; a fetch from anything else goes through load() as before.
    static constexpr std::size_t words_per_page = (std::size_t{1} << page_bits) / 4;
    struct FetchPage {
        u32 page = no_page;
        u32 context = 0;
        u32 tlb_generation = 0;
        u32 frame = 0;       // Where the page's first word is, physically
        bool cached = false; // Whether its fetches go through the instruction cache
        const u8* host = nullptr;
        DecodedWord* decoded = nullptr; // The page's words, which never move once made
    };
    FetchPage fetch_page_;
    std::unordered_map<u32, std::vector<DecodedWord>> decoded_pages_;
    DecodedWord uncached_word_; // A fetch from elsewhere, decoded each time
};
