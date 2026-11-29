#include "ee/ee_spinning_thread.h"

#include <catch2/catch_test_macros.hpp>

namespace {

constexpr u32 get_thread_id = 47;
constexpr u32 signal_sema = 66;
constexpr u32 wait_sema = 68;

bool call(EeSpinningThread& watch, EeState& state, u32 address, u32 number) {
    state.gpr[3].dwords[0] = number;
    return watch.about_to_call(state, address);
}

// One turn of a thread that locks, asks which thread it is and unlocks. Returns whether any of
// its calls was found to be spinning.
bool turn(EeSpinningThread& watch, EeState& state) {
    bool spinning = call(watch, state, 0x1000, wait_sema);
    spinning = call(watch, state, 0x2000, get_thread_id) || spinning;
    return call(watch, state, 0x3000, signal_sema) || spinning;
}

} // namespace

TEST_CASE("a thread making the same calls turn after turn is spinning") {
    EeSpinningThread watch;
    EeState state{};

    CHECK_FALSE(turn(watch, state));
    CHECK_FALSE(turn(watch, state));
    CHECK_FALSE(turn(watch, state));
    CHECK(turn(watch, state)); // The fourth turn the same
}

TEST_CASE("an interrupt, or a call that does something, starts the count again") {
    EeSpinningThread watch;
    EeState state{};
    for (int i = 0; i < 3; ++i) {
        turn(watch, state);
    }
    watch.interrupted();
    CHECK_FALSE(turn(watch, state));
    CHECK_FALSE(turn(watch, state));
    CHECK_FALSE(turn(watch, state));
    CHECK(turn(watch, state));

    CHECK_FALSE(call(watch, state, 0x4000, 0x40)); // CreateSema
    CHECK_FALSE(turn(watch, state));
}

TEST_CASE("a thread whose registers change from turn to turn isn't spinning") {
    EeSpinningThread watch;
    EeState state{};
    for (int i = 0; i < 16; ++i) {
        state.gpr[16].dwords[0] = static_cast<u64>(i); // It counts in s0
        CHECK_FALSE(turn(watch, state));
    }
}

TEST_CASE("a call that wasn't made isn't counted twice") {
    EeSpinningThread watch;
    EeState state{};
    for (int i = 0; i < 4; ++i) {
        turn(watch, state);
    }
    // Stopped at its next call, and come to again after nothing happened: still spinning.
    REQUIRE(call(watch, state, 0x1000, wait_sema));
    watch.not_made();
    REQUIRE(call(watch, state, 0x1000, wait_sema));
    watch.not_made();
    CHECK(call(watch, state, 0x1000, wait_sema));
}
