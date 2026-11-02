#include "ee/ee.h"

#include <utility>

Ee::Ee(Scheduler& scheduler, std::unique_ptr<EeEngine> engine)
    : Process{scheduler, "ee", ticks_per_ee_cycle}, engine_{std::move(engine)} {}

void Ee::main() {
    for (;;) {
        if (next_engine_) {
            engine_ = std::move(next_engine_);
        }
        wait_parked(engine_->run(state_, cycles_until_limit()));
    }
}

void Ee::set_interrupt_line(u32 line, bool asserted) {
    u32& cause = state_.cop0[cop0::cause];
    cause = asserted ? cause | line : cause & ~line;
}

void Ee::catch_up() {
    wait(engine_->take_elapsed_cycles());
}

void Ee::update_budget() {
    engine_->set_remaining_cycles(cycles_until_limit());
}
