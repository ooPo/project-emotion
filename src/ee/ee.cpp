#include "ee/ee.h"

#include "common/host_float.h"
#include "ee/ee_exceptions.h"
#include "vu/vu_arithmetic.h"

#include <algorithm>
#include <limits>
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
            count_unrun_cycles();
            engine_->set_may_pass(cycles_may_pass());
            spent = engine_->run(state_, cycles_until_limit());
        }
        if (engine_->ended_idle()) {
            // A loop polling another domain looks again a while after it read, by guest time.
            const Tick look_again =
                engine_->idle_polls_another_domain()
                    ? last_remote_read() + remote_poll_interval * ticks_per_ee_cycle
                    : never_look_again;
            // One polling a timer looks again at its next tick, when it would read differently.
            const Tick changes = engine_->idle_changes_at();
            wait_idle(spent - engine_->skipped_cycles(),
                      std::min({look_again, changes, compare_time()}));
        } else {
            wait_parked(spent);
        }
    }
}

void Ee::count_unrun_cycles() {
    const u64 cycles = now() / ticks_per_ee_cycle;
    while (state_.cycles < cycles) {
        const u64 step = std::min<u64>(cycles - state_.cycles, std::numeric_limits<u32>::max());
        advance_ee_cycles(state_, static_cast<u32>(step));
    }
}

Tick Ee::compare_time() const {
    // Count runs on from where the engine left it, all of whose cycles are counted by now.
    const u32 ahead = state_.cop0[cop0::compare] - state_.cop0[cop0::count];
    const u64 reached = state_.cycles + (ahead != 0 ? ahead : u64{1} << 32);
    return reached * ticks_per_ee_cycle;
}

void Ee::set_interrupt_line(u32 line, bool asserted) {
    u32& cause = state_.cop0[cop0::cause];
    cause = asserted ? cause | line : cause & ~line;
}

void Ee::catch_up() {
    wait(engine_->take_elapsed_cycles());
}

// An event something the EE ran scheduled, without a device access around it, as VCALLMS starting
// VU0 does. Its cycles not yet passed on to now() count against the nearer limit, so as not to
// suspend it inside whatever scheduled the event.
void Ee::limit_lowered() {
    if (!engine_) {
        return;
    }
    const u64 until = cycles_until_limit();
    const u64 elapsed = engine_->elapsed_cycles();
    engine_->set_remaining_cycles(until > elapsed ? until - elapsed : 0);
    engine_->set_may_pass(cycles_may_pass());
}

void Ee::update_budget() {
    engine_->set_remaining_cycles(cycles_until_limit());
    engine_->set_may_pass(cycles_may_pass());
}
