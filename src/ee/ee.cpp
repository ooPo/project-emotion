#include "ee/ee.h"

#include "common/host_float.h"
#include "vu/vu_arithmetic.h"

#include <optional>

#include <utility>

Ee::Ee(Scheduler& scheduler, std::unique_ptr<EeEngine> engine)
    : Process{scheduler, "ee", ticks_per_ee_cycle}, engine_{std::move(engine)} {
    engine_->watch_remote_reads([this] { return remote_reads(); });
}

void Ee::main() {
    for (;;) {
        if (next_engine_) {
            engine_ = std::move(next_engine_);
            engine_->watch_remote_reads([this] { return remote_reads(); });
        }
        u64 spent = 0;
        {
            // VU0's macro instructions, done fast, need the host mode set for them.
            std::optional<host_float::Ps2Rounding> rounding;
            if (!exact_vu_floats()) {
                rounding.emplace();
            }
            spent = engine_->run(state_, cycles_until_limit());
        }
        if (engine_->ended_idle()) {
            // A loop polling another domain looks again a while after it read, by guest time.
            wait_idle(spent - engine_->skipped_cycles(),
                      engine_->idle_polls_another_domain()
                          ? last_remote_read() + remote_poll_interval * ticks_per_ee_cycle
                          : never_look_again);
        } else {
            wait_parked(spent);
        }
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
