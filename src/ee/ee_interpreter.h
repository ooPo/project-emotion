#pragma once

#include "bus/bus.h"
#include "ee/ee_decoder.h"
#include "ee/ee_engine.h"

#include <stdexcept>

// Thrown for guest behaviour the emulator can't handle yet, such as an exception before COP0
// exists. It ends the run with a message, rather than letting the guest continue incorrectly.
class EeFault : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

// Executes one instruction at a time. Every instruction costs one cycle for now, because pipeline
// timing isn't modelled yet.
class EeInterpreter final : public EeEngine {
public:
    explicit EeInterpreter(Bus& bus) : bus_{bus} {}

    u64 run(EeState& state, u64 max_cycles) override;

private:
    void step(EeState& state);
    void execute(EeState& state, EeOp op, EeInstruction in, u32 address);

    template <class T> T load(const EeState& state, u32 address);
    template <class T> void store(const EeState& state, u32 address, T value);

    void load_left(EeState& state, EeInstruction in, u32 address, bool doubleword);
    void load_right(EeState& state, EeInstruction in, u32 address, bool doubleword);
    void store_left(EeState& state, EeInstruction in, u32 address, bool doubleword);
    void store_right(EeState& state, EeInstruction in, u32 address, bool doubleword);

    Bus& bus_;
};
