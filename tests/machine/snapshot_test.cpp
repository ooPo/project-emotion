#include "machine/elf.h"
#include "machine/ps2.h"
#include "sim/scheduler.h"

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace {

constexpr Tick saved_at = 40000 * ticks_per_ee_cycle;
constexpr Tick stopped_at = 200000 * ticks_per_ee_cycle;

std::vector<u8> program(const std::string& name) {
    std::ifstream file{std::filesystem::path{PS2_TEST_PROGRAM_DIR} / name, std::ios::binary};
    return {std::istreambuf_iterator<char>{file}, {}};
}

struct Outcome {
    EeState ee;
    std::vector<u8> ram;
    Tick time;
};

Outcome outcome_of(Ps2& ps2) {
    const auto bytes = ps2.ram.bytes();
    return {ps2.ee.state(), {bytes.begin(), bytes.end()}, ps2.machine.scheduler().latest_time()};
}

void check_same(const Outcome& a, const Outcome& b) {
    CHECK(a.ee.pc == b.ee.pc);
    CHECK(std::ranges::equal(a.ee.gpr, b.ee.gpr,
                             [](const u128& x, const u128& y) { return x.dwords == y.dwords; }));
    CHECK(a.ee.cop0 == b.ee.cop0);
    CHECK(a.ram == b.ram);
    CHECK(a.time == b.time);
}

} // namespace

TEST_CASE("registered events keep their order, and closures aren't saved") {
    std::vector<u32> fired;

    const auto build = [&fired](Scheduler& scheduler) {
        return scheduler.register_event("note", [&fired](u32 value) { fired.push_back(value); });
    };

    Scheduler first;
    const EventType type = build(first);

    first.schedule(100, type, 2);
    first.schedule(50, type, 1);
    first.schedule(100, type, 3);
    first.schedule(75, [&fired] { fired.push_back(99); });

    StateArchive writer = StateArchive::for_saving();
    first.serialize(writer);
    const std::vector<u8> bytes = writer.take_bytes();

    Scheduler second;
    build(second);
    second.schedule(10, type, 77); // A new machine's own first events, which the state replaces.

    StateArchive reader = StateArchive::for_loading(bytes);
    second.serialize(reader);
    second.run_until(1000);

    CHECK(fired == std::vector<u32>{1, 2, 3});
}

TEST_CASE("a state from a different set of events is refused") {
    Scheduler first;
    first.register_event("one", [](u32) {});

    StateArchive writer = StateArchive::for_saving();
    first.serialize(writer);
    const std::vector<u8> bytes = writer.take_bytes();

    Scheduler second;
    second.register_event("two", [](u32) {});

    StateArchive reader = StateArchive::for_loading(bytes);
    CHECK_THROWS_AS(second.serialize(reader), StateError);
}

TEST_CASE("a machine resumes from a state just as if it had never stopped") {
    const std::string name = GENERATE("alu.elf", "draw.elf", "exceptions.elf", "fpu.elf", "gs.elf",
                                      "memory.elf", "mmi.elf", "scene.elf", "timer.elf", "tlb.elf");
    const std::vector<u8> elf = program(name);
    REQUIRE_FALSE(elf.empty());

    Ps2 uninterrupted = make_ps2();
    const auto entry = load_elf(elf, uninterrupted.bus);
    REQUIRE(entry);
    uninterrupted.ee.state().jump_to(entry->entry);
    uninterrupted.machine.run_until(saved_at);

    const std::vector<u8> state = uninterrupted.machine.save_state();

    uninterrupted.machine.run_until(stopped_at);
    const Outcome expected = outcome_of(uninterrupted);

    Ps2 resumed = make_ps2();
    resumed.machine.load_state(state);
    resumed.machine.run_until(stopped_at);

    check_same(expected, outcome_of(resumed));
}

TEST_CASE("a damaged state is refused") {
    Ps2 ps2 = make_ps2();
    std::vector<u8> state = ps2.machine.save_state();

    SECTION("cut short") {
        state.resize(state.size() / 2);
    }
    SECTION("with extra bytes") {
        state.push_back(0);
    }
    SECTION("from something else") {
        state[10] ^= 0xFF;
    }

    Ps2 other = make_ps2();
    CHECK_THROWS_AS(other.machine.load_state(state), StateError);
}

TEST_CASE("a state with a disc needs that disc") {
    Ps2 ps2 = make_ps2();
    ps2.cdvd.insert_disc(Cdvd::DiscType::Ps2Dvd, [](u32, std::span<u8>) {});

    const std::vector<u8> state = ps2.machine.save_state();

    Ps2 empty = make_ps2();
    CHECK_THROWS_AS(empty.machine.load_state(state), StateError);

    Ps2 ready = make_ps2();
    ready.cdvd.insert_disc(Cdvd::DiscType::Ps2Dvd, [](u32, std::span<u8>) {});
    CHECK_NOTHROW(ready.machine.load_state(state));
}
