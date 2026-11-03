#pragma once

#include "bus/bus.h"
#include "ee/ee_decoder.h"
#include "ee/ee_engine.h"
#include "ee/ee_mmu.h"
#include "vu/vector_unit.h"

#include <array>
#include <functional>
#include <stdexcept>

// Thrown for guest behaviour the emulator can't handle yet, such as a valid instruction it doesn't
// have. It ends the run with a message, rather than letting the guest continue incorrectly.
class EeFault : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

// Executes one instruction at a time. Every instruction costs one cycle for now, because pipeline
// timing isn't modelled yet.
class EeInterpreter final : public EeEngine {
public:
    // COP2 instructions need `vector_units`, and stop with a fault without them.
    explicit EeInterpreter(Bus& bus, VectorUnits* vector_units = nullptr)
        : bus_{bus}, vector_units_{vector_units} {}

    // Called before each instruction with its address and word, for tracing.
    using TraceHook = std::function<void(const EeState&, u32 address, u32 raw)>;

    void set_trace_hook(TraceHook hook) { trace_hook_ = std::move(hook); }

    u64 run(EeState& state, u64 max_cycles) override;
    u64 take_elapsed_cycles() override;
    void set_remaining_cycles(u64 cycles) override { remaining_cycles_ = cycles; }
    void set_breakpoint(u32 address, Breakpoint action) override {
        breakpoint_address_ = address;
        breakpoint_ = std::move(action);
    }

private:
    void step(EeState& state);
    void execute(EeState& state, EeOp op, EeInstruction in, u32 address);

    EeTranslation translate(EeState& state, u32 address, EeAccess access);
    void skip_idle_loop(EeState& state, u32 branch_address);

    template <class T> T load(EeState& state, u32 address, EeAccess access = EeAccess::Load);
    template <class T> void store(EeState& state, u32 address, T value);

    void load_left(EeState& state, EeInstruction in, u32 address, bool doubleword);
    void load_right(EeState& state, EeInstruction in, u32 address, bool doubleword);
    void store_left(EeState& state, EeInstruction in, u32 address, bool doubleword);
    void store_right(EeState& state, EeInstruction in, u32 address, bool doubleword);

    VectorUnits& cop2(EeState& state, u32 address);

    Bus& bus_;
    VectorUnits* vector_units_;
    TraceHook trace_hook_;
    Breakpoint breakpoint_;
    u32 breakpoint_address_ = 0;
    u64 elapsed_cycles_ = 0;
    u64 remaining_cycles_ = 0;
    u32 fetch_tlb_hint_ = 0;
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
    };

    static constexpr u32 no_page = 0xFFFFFFFF;

    static constexpr std::size_t remembered_pages = 256;

    std::array<std::array<TranslatedPage, remembered_pages>, 3> translated_pages_;
};
