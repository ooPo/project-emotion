#pragma once

#include "common/state_archive.h"
#include "ee/ee_engine.h"
#include "ee/ee_state.h"
#include "sim/process.h"

#include <memory>
#include <utility>

class Ee : public Process {
public:
    void serialize(StateArchive& archive) {
        archive(state_);
        EeEngine& engine = next_engine_ ? *next_engine_ : *engine_;
        engine.serialize(archive);
        if (archive.loading()) {
            engine.forget_code();
        }
    }

    Ee(Scheduler& scheduler, std::unique_ptr<EeEngine> engine);

    EeState& state() { return state_; }

    const EeEngine& engine() const { return *engine_; }

    // Takes effect at the next run, because the EE may be suspended inside the current engine.
    // The new engine continues from the same state.
    void set_engine(std::unique_ptr<EeEngine> engine) { next_engine_ = std::move(engine); }

    // Passes a breakpoint to the engine that will run next.
    void set_breakpoint(u32 address, EeEngine::Breakpoint action) {
        (next_engine_ ? next_engine_ : engine_)->set_breakpoint(address, std::move(action));
    }

    // Sets or clears an interrupt line, given as its Cause.IP bit.
    void set_interrupt_line(u32 line, bool asserted);

    void set_cp0_condition(bool condition) { state_.cp0_condition = condition; }

    // Brings guest time up to the running instruction. This may suspend the EE mid-instruction.
    void catch_up();

    // Shortens the current run after a device access, in case it scheduled an event.
    void update_budget();

private:
    // How long a loop polling another domain's register, such as SIF's flags or the GS's CSR,
    // stays idle before reading it again: about 3.5 µs, under a quarter of a scanline.
    static constexpr u64 remote_poll_interval = 1024;

    void main() override;

    EeState state_;
    std::unique_ptr<EeEngine> engine_;
    std::unique_ptr<EeEngine> next_engine_;
};
