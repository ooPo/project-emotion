#include "ee/ee.h"
#include "ee/ee_engine.h"
#include "machine/ps2.h"

#include <algorithm>
#include <array>
#include <catch2/catch_test_macros.hpp>
#include <memory>
#include <vector>

namespace {

// Pretends to execute one instruction per cycle, and records how it was called.
class StubEngine : public EeEngine {
public:
    explicit StubEngine(u64& calls, u32 step = 4) : calls_{calls}, step_{step} {}

    u64 run(EeState& state, u64 max_cycles) override {
        ++calls_;
        state.pc += static_cast<u32>(max_cycles) * step_;
        return max_cycles;
    }

private:
    u64& calls_;
    u32 step_;
};

// Skips each run whole, as an idle loop is skipped, running no cycle and so ticking no Count,
// and records what Count and Cause were when each run began.
class IdleEngine : public EeEngine {
public:
    struct Run {
        u32 count;
        u32 cause;
    };

    explicit IdleEngine(std::vector<Run>& runs) : runs_{runs} {}

    u64 run(EeState& state, u64 max_cycles) override {
        runs_.push_back({state.cop0[cop0::count], state.cop0[cop0::cause]});
        skipped_ = max_cycles;
        return max_cycles;
    }
    bool ended_idle() const override { return true; }
    u64 skipped_cycles() const override { return skipped_; }

private:
    std::vector<Run>& runs_;
    u64 skipped_ = 0;
};

} // namespace

TEST_CASE("reset sets the state the manual defines") {
    const EeState state;

    CHECK(state.pc == 0xBFC00000);
    CHECK((state.cop0[cop0::status] & cop0::status_erl) != 0);
    CHECK((state.cop0[cop0::status] & cop0::status_bev) != 0);
    CHECK(state.cop0[cop0::cause] == cop0::cause_at_reset); // Measured, not the manual's
    CHECK(state.cop0[cop0::config] == 0);
    CHECK(state.cop0[cop0::random] == 47);
    CHECK(state.cop0[cop0::prid] >> 8 == 0x2E);
}

TEST_CASE("reset clears a used state") {
    EeState state;
    state.pc = 0x1000;
    state.gpr[4].dwords[1] = 5;
    state.sa = 3;

    state.reset();

    CHECK(state.pc == 0xBFC00000);
    CHECK(state.gpr[4].dwords[1] == 0);
    CHECK(state.sa == 0);
}

TEST_CASE("the EE runs its engine for the time it's given") {
    u64 calls = 0;
    Ps2 ps2 = make_ps2();
    ps2.ee.set_engine(std::make_unique<StubEngine>(calls));

    ps2.machine.run_until(1000 * ticks_per_ee_cycle);

    CHECK(calls > 0);
    CHECK(ps2.ee.now() == 1000 * ticks_per_ee_cycle);
    CHECK(ps2.ee.state().pc == 0xBFC00000 + 1000 * 4);
}

TEST_CASE("a new engine continues from the same state") {
    u64 first_calls = 0;
    u64 second_calls = 0;
    Ps2 ps2 = make_ps2();
    ps2.ee.set_engine(std::make_unique<StubEngine>(first_calls, 4));

    ps2.machine.run_until(100 * ticks_per_ee_cycle);
    const u64 first_calls_before_swap = first_calls;

    ps2.ee.set_engine(std::make_unique<StubEngine>(second_calls, 8));
    ps2.machine.run_until(200 * ticks_per_ee_cycle);

    CHECK(first_calls == first_calls_before_swap);
    CHECK(second_calls > 0);
    CHECK(ps2.ee.state().pc == 0xBFC00000 + 100 * 4 + 100 * 8);
}

TEST_CASE("the stock machine maps RAM and the BIOS ROM") {
    const std::array<u8, 4> bios{0x11, 0x22, 0x33, 0x44};
    Ps2 ps2 = make_ps2(bios);

    CHECK(ps2.bus.read<u32>(ps2_rom_base) == 0x44332211);
    CHECK_FALSE(ps2.bus.writable(ps2_rom_base));
    CHECK(ps2.bus.writable(ps2_ram_size - 1));
    CHECK_FALSE(ps2.bus.writable(ps2_ram_size));
}

TEST_CASE("Count keeps counting while the EE is idle") {
    // On a PS2 Count advances every cycle, idle or not, and Bink films play by it.
    std::vector<IdleEngine::Run> runs;
    Ps2 ps2 = make_ps2();
    ps2.ee.set_engine(std::make_unique<IdleEngine>(runs));
    ps2.ee.state().cop0[cop0::compare] = 0xFFFFFFFF;

    ps2.machine.run_until(10'000 * ticks_per_ee_cycle);
    const auto seen = runs.size();
    ps2.machine.run_until(1'000'000 * ticks_per_ee_cycle);

    REQUIRE(runs.size() > seen);
    CHECK(runs[seen].count >= 10'000);
    CHECK(ps2.ee.state().cycles <= 1'000'000);
    CHECK(ps2.ee.state().cop0[cop0::count] == static_cast<u32>(ps2.ee.state().cycles));
}

TEST_CASE("an idle EE wakes when Count reaches Compare") {
    std::vector<IdleEngine::Run> runs;
    Ps2 ps2 = make_ps2();
    ps2.ee.set_engine(std::make_unique<IdleEngine>(runs));
    ps2.ee.state().cop0[cop0::compare] = 50'000;

    ps2.machine.run_until(60'000 * ticks_per_ee_cycle);

    const auto woken = std::ranges::find_if(
        runs, [](const IdleEngine::Run& run) { return (run.cause & cop0::cause_ip7) != 0; });
    REQUIRE(woken != runs.end());
    CHECK(woken->count == 50'000);
}
