#pragma once

#include "bus/bus.h"
#include "ee/ee_decoder.h"
#include "ee/ee_cost_model.h"
#include "ee/ee_engine.h"
#include "ee/ee_mmu.h"
#include "ee/ee_poll_loop.h"
#include "vu/vector_unit.h"

#include <array>
#include <functional>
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

    // Charges by ee_timing.h. Only run() and step() do: not the calls a JIT makes.
    void use_timing(bool timed) { timed_ = timed; }

    u64 run(EeState& state, u64 max_cycles) override;
    bool ended_idle() const override { return ended_idle_; }
    void watch_remote_reads(ReadCount count) override { remote_reads_ = std::move(count); }
    bool idle_polls_another_domain() const override { return polls_remote_; }
    u64 skipped_cycles() const override { return skipped_cycles_; }
    void clear_idle() {
        ended_idle_ = false;
        polls_remote_ = false;
        skipped_cycles_ = 0;
        no_poll_loop_at_.reset();
    }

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
    bool timed() const { return timed_; }
    // With timing, for a JIT: issues an instruction fetched from `physical`, through the
    // instruction cache if `cached`, as step() would; then, once it has run, retires it with the
    // way the program goes on, spends its wait as run() would, and says whether the next
    // instruction may run without returning to run(): if there's time left and no interrupt.
    void timed_issue(EeState& state, u32 address, u32 raw, u32 physical, bool cached);
    // The same, decoded already.
    void timed_issue(EeState& state, u32 address, const ee_timing::Decoded& decoded, u32 physical,
                     bool cached) {
        issued_ = decoded;
        const ee_timing::Issue issue =
            state.timing.issue(issued_, address, state.cycles, physical, cached);
        if (issue.spent != 0) {
            spend(state, 1);
        }
        state.stall += issue.wait;
        state.timing.stall_at_issue = state.stall;
    }
    bool timed_retire(EeState& state, u32 address, ee_timing::Flow flow);
    // The same, for an instruction execute_fetched() ran, with the flow as it left it.
    bool timed_retire_fetched(EeState& state, u32 address, bool in_delay_slot);
    u64 remaining_cycles() const { return remaining_cycles_; }
    // Where an instruction would be fetched from, or nothing if fetching it would fault.
    std::optional<EeTranslation> fetch_translation(EeState& state, u32 address);
    // Where a load or store would go, or nothing if it would fault. Only call it for an address
    // that was just reached without a fault, since a failed translation records the fault.
    std::optional<EeTranslation> data_translation(EeState& state, u32 address, EeAccess access);
    bool tracing() const { return trace_hook_ != nullptr; }
    // Whether a poll loop is under way, which the interpreter must finish, as only it skips them.
    bool poll_armed() const { return poll_loop_.has_value(); }
    // Skips the rest of the slice at once if the run starts where a poll loop was just skipped,
    // and every load it makes would read what the last pass did, so that the pass would go the
    // same way again. Returns whether it did.
    bool skip_known_poll(EeState& state);
    // Whether a breakpoint is waiting from `start` up to `end`.
    bool has_breakpoint() const { return breakpoint_ != nullptr; }
    // Where run() keeps the cycles it has left, which a JIT's compiled code checks.
    const u64* remaining_cycles_address() const { return &remaining_cycles_; }
    bool breakpoint_between(u32 start, u32 end) const {
        return breakpoint_ && breakpoint_address_ >= start && breakpoint_address_ < end;
    }
    u64 take_elapsed_cycles() override;
    void serialize(StateArchive& archive) override {
        bool armed = poll_loop_.has_value();
        ArmedLoop loop = poll_loop_.value_or(ArmedLoop{});
        archive(armed, loop.start, loop.branch, loop.loads, poll_reads_, reads_at_arm_);
        poll_loop_ = armed ? std::optional{loop} : std::nullopt;
    }

    Counts counts() const override {
        return {{"idle loops skipped", idle_skips_},
                {"poll loops skipped", poll_skips_},
                {"of them without a pass", known_poll_skips_}};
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
    ee_timing::Decoded issue(EeState& state, u32 address, u32 raw);
    // Then, once it has run, records when its result is ready.
    void retire(EeState& state, const ee_timing::Decoded& decoded, u32 address,
                bool in_delay_slot);

    EeTranslation translate(EeState& state, u32 address, EeAccess access);
    void skip_idle_loop(EeState& state, u32 branch_address);
    void arm_poll_loop(EeState& state);
    void skip_poll_loop(EeState& state, u32 branch_address);

    template <class T> T load(EeState& state, u32 address, EeAccess access = EeAccess::Load);
    // The cycles a load from outside the scratchpad waits beyond its own, by where it went.
    // `accelerated_line` is the uncached-accelerated buffer's line, which it moves on.
    u32 load_wait(const EeTranslation& target, u32& accelerated_line) const;
    // What kind of memory an access reaches, for ee_cost_model.h.
    ee_cost_model::Kind cost_kind(const EeTranslation& target) const;
    // Waits until the last MULT's or DIV's result is in HI and LO.
    void wait_for_hilo(EeState& state);
    template <class T> void store(EeState& state, u32 address, T value);

    void load_left(EeState& state, EeInstruction in, u32 address, bool doubleword);
    void load_right(EeState& state, EeInstruction in, u32 address, bool doubleword);
    void store_left(EeState& state, EeInstruction in, u32 address, bool doubleword);
    void store_right(EeState& state, EeInstruction in, u32 address, bool doubleword);

    VectorUnits& cop2(EeState& state, u32 address);

    Bus& bus_;
    VectorUnits* vector_units_;
    bool timed_ = false;
    EeTranslation fetch_target_{}; // Where the last fetch went, for the timing
    ee_timing::Decoded issued_{};  // The instruction issued last, for the timing
    TraceHook trace_hook_;
    Breakpoint breakpoint_;
    u32 breakpoint_address_ = 0;
    u64 elapsed_cycles_ = 0;
    u64 remaining_cycles_ = 0;
    bool ended_idle_ = false;
    u32 fetch_tlb_hint_ = 0;

    // A poll loop found around the running load, which skips the rest of the slice when its
    // branch goes round again. A pass can span runs, so it lasts until the code leaves the loop,
    // and goes into saved states.
    struct ArmedLoop {
        u32 start;
        u32 branch;
        u64 loads;
    };
    std::optional<ArmedLoop> poll_loop_;

    // What the armed loop's pass has read, and, once it goes round, the loop it was. A skipped
    // pass leaves the next run in the branch's delay slot.
    struct PollRead {
        u32 address;
        u32 bytes;
        u64 value;
    };
    struct KnownPoll {
        u32 start;
        u32 branch;
        std::vector<PollRead> reads;
        bool remote; // It read another domain, where when it reads matters
    };
    std::vector<PollRead> poll_reads_;
    std::optional<KnownPoll> known_poll_;
    ReadCount remote_reads_;
    u64 reads_at_arm_ = 0;      // The count when the armed loop's pass began
    bool polls_remote_ = false; // Whether the pass that ended the run read another domain
    u64 skipped_cycles_ = 0;
    u64 idle_skips_ = 0;
    u64 poll_skips_ = 0;
    u64 known_poll_skips_ = 0;
    std::optional<u64> peek(EeState& state, u32 address, u32 bytes);

    // What find_ee_poll_loop() said about each load, with the words it could have looked at,
    // since a loop is looked for again each time it comes round. While those words stay the
    // same, so does the answer, whatever the addresses map to.
    struct PollLoopAnswer {
        std::array<u32, 34> words;
        std::optional<EePollLoop> loop;
    };
    std::unordered_map<u32, PollLoopAnswer> poll_loop_answers_;

    // A load with no poll loop around it, for the rest of the run, so that a loop that counts
    // as it polls isn't looked at on every pass. That answer comes from the code alone, so
    // remembering it can't change what happens, wherever a run stops. A loop whose loads aren't
    // stable just now is looked at again each time.
    std::optional<u32> no_poll_loop_at_;
    std::optional<EePollLoop> find_poll_loop(EeState& state);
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
};
