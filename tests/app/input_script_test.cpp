#include "app/input_script.h"
#include "machine/ps2.h"

#include <array>
#include <catch2/catch_test_macros.hpp>
#include <cstring>
#include <filesystem>

namespace {

constexpr Tick second = 294'912'000 * ticks_per_ee_cycle;

} // namespace

TEST_CASE("a step names an action and what it waits for") {
    const auto press = parse_step("cross after 2.5");
    REQUIRE(press);
    CHECK(press->action == ScriptStep::Action::Press);
    CHECK(press->button == Pad::Button::Cross);
    CHECK(press->trigger == ScriptStep::Trigger::After);
    CHECK(press->span == second * 5 / 2);

    const auto file = parse_step("start after file:SZ/SONIC.ELF +3");
    REQUIRE(file);
    CHECK(file->trigger == ScriptStep::Trigger::File);
    CHECK(file->subject == "SZ/SONIC.ELF");
    CHECK(file->delay == 3 * second);

    const auto line = parse_step("wait after line:Loaded, cdrom0 +0.5");
    REQUIRE(line);
    CHECK(line->action == ScriptStep::Action::Wait);
    CHECK(line->subject == "Loaded, cdrom0");
    CHECK(line->delay == second / 2);

    const auto memory = parse_step("cross after memory:0x3A1F20=5");
    REQUIRE(memory);
    CHECK(memory->address == 0x3A1F20);
    CHECK(memory->value == 5);

    const auto still = parse_step("circle after still:0.5");
    REQUIRE(still);
    CHECK(still->trigger == ScriptStep::Trigger::Still);
    CHECK(still->span == second / 2);

    CHECK(parse_step("cross after change")->trigger == ScriptStep::Trigger::Change);
    const auto settled = parse_step("cross after new:0.5");
    REQUIRE(settled);
    CHECK(settled->trigger == ScriptStep::Trigger::New);
    CHECK(settled->span == second / 2);
    CHECK(parse_step("cross")->span == 0);

    const auto stick = parse_step("left:128,0 for 4 after 1");
    REQUIRE(stick);
    CHECK(stick->action == ScriptStep::Action::Stick);
    CHECK(stick->stick == Pad::Stick::Left);
    CHECK(stick->y == 0);
    CHECK(stick->held == 4 * second);
    CHECK(stick->span == second);

    const auto held = parse_step("right for 37 after 2");
    REQUIRE(held);
    CHECK(held->action == ScriptStep::Action::Press);
    CHECK(held->button == Pad::Button::Right);
    CHECK(held->held == 37 * second);
    CHECK(held->span == 2 * second);
}

TEST_CASE("a step that doesn't read is refused, saying why") {
    for (const char* text : {"", "jump", "cross before 2", "cross after", "cross after soon",
                             "cross after memory:0x3=1", "left:300,0 for 1", "left:128,0",
                             "cross after 1 +x", "cross after 1 2", "right for", "right for 0"}) {
        INFO(text);
        CHECK_FALSE(parse_step(text));
    }
}

namespace {

// Whether the pad reports a button held, through a read as the IOP's pad driver makes one.
bool held(Pad& pad, Pad::Button button) {
    const std::array<u8, 5> command{0x01, 0x42, 0x00, 0x00, 0x00};
    std::array<u8, 5> reply{};
    pad.exchange(command, reply);
    const u16 buttons = static_cast<u16>(reply[3] | (reply[4] << 8));
    return (buttons & (1U << static_cast<u32>(button))) == 0;
}

bool cross_held(Pad& pad) {
    return held(pad, Pad::Button::Cross);
}

constexpr Tick field = second / 60;

} // namespace

TEST_CASE("a step waits for a word of RAM, from the step before, and presses once it holds") {
    Ps2 ps2 = make_ps2();
    InputScript script{
        {*parse_step("wait after 0.05"), *parse_step("cross after memory:0x1000=7")}};

    Tick now = 0;
    const auto run_field = [&] {
        now += field;
        ps2.machine.run_until(now);
        script.advance(ps2, now);
    };

    run_field();
    CHECK_FALSE(script.finished()); // Waiting the 0.05 s, then for the word
    for (int i = 0; i < 6; ++i) {
        run_field();
    }
    CHECK_FALSE(script.finished());
    CHECK_FALSE(cross_held(ps2.sio2.pad()));

    const u32 seven = 7;
    std::memcpy(ps2.ram.bytes().data() + 0x1000, &seven, sizeof(seven));
    run_field();
    CHECK(script.finished());
    ps2.machine.run_until(now + 1);
    CHECK(cross_held(ps2.sio2.pad()));
}

TEST_CASE(
    "a script carries on from its progress beside a state, with presses under way or to come") {
    const std::filesystem::path progress =
        std::filesystem::temp_directory_path() / "input_script_test.script";
    const std::vector<ScriptStep> steps{*parse_step("cross after 0.1"),
                                        *parse_step("start after 5")};

    Ps2 first = make_ps2();
    InputScript script{steps};
    const Tick saved_at = second / 5; // Cross is held for about a second from 0.1 s
    first.machine.run_until(saved_at);
    script.advance(first, saved_at);
    first.machine.run_until(saved_at + 1);
    REQUIRE(cross_held(first.sio2.pad()));
    script.save_progress(progress);

    // As if loaded from a state saved then: the button is down, and the press's end was an
    // event the state didn't keep.
    Ps2 resumed = make_ps2();
    resumed.machine.run_until(saved_at);
    resumed.sio2.pad().set_button(Pad::Button::Cross, true);
    InputScript carried{steps};
    REQUIRE(carried.load_progress(progress, resumed));
    // Once Cross went in, Start's time was known: 5 s on, at 5.2 s, still to come.
    CHECK(carried.finished());
    resumed.machine.run_until(saved_at + 2 * second);
    CHECK_FALSE(cross_held(resumed.sio2.pad()));
    CHECK_FALSE(held(resumed.sio2.pad(), Pad::Button::Start));
    resumed.machine.run_until(saved_at + 5 * second + 1);
    CHECK(held(resumed.sio2.pad(), Pad::Button::Start));
    std::filesystem::remove(progress);
}

TEST_CASE("a step that starts with pad2 is the second controller's") {
    const auto second = parse_step("pad2 cross for 0.5 after 2");
    REQUIRE(second.has_value());
    CHECK(second->second_pad);
    CHECK(second->button == Pad::Button::Cross);
    const auto first = parse_step("cross after 2");
    REQUIRE(first.has_value());
    CHECK(!first->second_pad);
    CHECK(!parse_step("pad2").has_value());
}
