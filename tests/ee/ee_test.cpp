#include "ee/ee.h"
#include "ee/ee_engine.h"
#include "machine/ps2.h"

#include <array>
#include <catch2/catch_test_macros.hpp>
#include <memory>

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

} // namespace

TEST_CASE("reset sets the state the manual defines") {
    const EeState state;

    CHECK(state.pc == 0xBFC00000);
    CHECK((state.cop0[cop0::status] & cop0::status_erl) != 0);
    CHECK((state.cop0[cop0::status] & cop0::status_bev) != 0);
    CHECK(state.cop0[cop0::cause] == 0);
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
    Ps2 ps2 = make_ps2(std::make_unique<StubEngine>(calls));

    ps2.machine.run_until(1000 * ticks_per_ee_cycle);

    CHECK(calls > 0);
    CHECK(ps2.ee.now() == 1000 * ticks_per_ee_cycle);
    CHECK(ps2.ee.state().pc == 0xBFC00000 + 1000 * 4);
}

TEST_CASE("a new engine continues from the same state") {
    u64 first_calls = 0;
    u64 second_calls = 0;
    Ps2 ps2 = make_ps2(std::make_unique<StubEngine>(first_calls, 4));

    ps2.machine.run_until(100 * ticks_per_ee_cycle);
    const u64 first_calls_before_swap = first_calls;

    ps2.ee.set_engine(std::make_unique<StubEngine>(second_calls, 8));
    ps2.machine.run_until(200 * ticks_per_ee_cycle);

    CHECK(first_calls == first_calls_before_swap);
    CHECK(second_calls > 0);
    CHECK(ps2.ee.state().pc == 0xBFC00000 + 100 * 4 + 100 * 8);
}

TEST_CASE("the stock machine maps RAM and the BIOS ROM") {
    u64 calls = 0;
    const std::array<u8, 4> bios{0x11, 0x22, 0x33, 0x44};
    Ps2 ps2 = make_ps2(std::make_unique<StubEngine>(calls), bios);

    CHECK(ps2.bus.read<u32>(ps2_rom_base) == 0x44332211);
    CHECK_FALSE(ps2.bus.writable(ps2_rom_base));
    CHECK(ps2.bus.writable(ps2_ram_size - 1));
    CHECK_FALSE(ps2.bus.writable(ps2_ram_size));
}
