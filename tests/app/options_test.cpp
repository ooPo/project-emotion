#include "app/options.h"

#include <catch2/catch_test_macros.hpp>

#include <initializer_list>
#include <string_view>
#include <vector>

namespace {

std::expected<Options, int> parse(std::initializer_list<std::string_view> args) {
    const std::vector<std::string_view> list{args};
    return parse_options(list);
}

} // namespace

TEST_CASE("options: a program and its cycles, with options anywhere among them") {
    const auto options = parse({"--stats", "demo.elf", "--window", "5000", "--one-thread"});
    REQUIRE(options);
    CHECK(options->program_path == "demo.elf");
    CHECK(options->bios_path.empty());
    CHECK(options->cycles == 5000);
    CHECK(options->stats);
    CHECK(options->window);
    CHECK_FALSE(options->threaded);
    CHECK(options->jit);
    CHECK(options->gpu_gs);
}

TEST_CASE("options: --bios takes the place of the program") {
    const auto options = parse({"--config", "console.cfg", "--bios", "bios.bin", "4000000000"});
    REQUIRE(options);
    CHECK(options->bios_path == "bios.bin");
    CHECK(options->program_path.empty());
    CHECK(options->config_path == "console.cfg");
    CHECK(options->cycles == 4'000'000'000);

    CHECK(parse({"--bios", "bios.bin"})->cycles == Options::default_cycles);
    CHECK(parse({"--bios", "bios.bin", "demo.elf", "5000"}).error() == 2);
}

TEST_CASE("options: the reference is interpreted, on one thread, drawing on the CPU") {
    const auto options = parse({"--reference", "--bios", "bios.bin"});
    REQUIRE(options);
    CHECK_FALSE(options->threaded);
    CHECK_FALSE(options->jit);
    CHECK_FALSE(options->gpu_gs);

    CHECK(parse({"--reference", "--lookahead", "512", "--bios", "bios.bin"}).error() == 1);
    CHECK(parse({"--reference", "--realtime", "--bios", "bios.bin"}).error() == 1);
    CHECK(parse({"--interpreter", "--unit-costs", "--bios", "bios.bin"}).error() == 1);
}

TEST_CASE("options: presses, sticks and steps may each be given many times") {
    const auto options =
        parse({"--press", "cross@100", "--stick", "left:0,255@200+50", "--press", "start@300",
               "--step", "cross after 2.5", "--step", "wait after line:Loaded", "demo.elf"});
    REQUIRE(options);
    REQUIRE(options->presses.size() == 2);
    CHECK(options->presses[0].button == Pad::Button::Cross);
    CHECK(options->presses[1].cycle == 300);
    REQUIRE(options->sticks.size() == 1);
    CHECK(options->sticks[0].stick == Pad::Stick::Left);
    CHECK(options->sticks[0].x == 0);
    CHECK(options->sticks[0].y == 255);
    CHECK(options->sticks[0].cycle == 200);
    CHECK(options->sticks[0].duration == 50);
    CHECK(options->steps.size() == 2);
}

TEST_CASE("options: values with a number after an @, and several values") {
    const auto options =
        parse({"--save-state", "a@b.state@0", "--screenshots", "menu@1000", "--record-gs",
               "frame.cmd@2", "--milestone-frame", "Loaded", "500", "out.ppm", "demo.elf"});
    REQUIRE(options);
    CHECK(options->save_state_path == "a@b.state");
    CHECK(options->save_state_cycle == 0);
    CHECK(options->screenshot_subject == "menu");
    CHECK(options->screenshot_interval == 1000);
    CHECK(options->record_gs_path == "frame.cmd");
    CHECK(options->record_gs_frames == 2);
    CHECK(options->milestone == "Loaded");
    CHECK(options->milestone_after == 500);
    CHECK(options->milestone_path == "out.ppm");
}

TEST_CASE("options: realtime's licences") {
    const Options some = *parse({"--realtime", "--licences", "steps,lookahead", "demo.elf"});
    REQUIRE(some.licences);
    CHECK(some.licences->lookahead == RealtimeLicences{}.lookahead);
    CHECK(some.licences->granularity.gif_quadwords == RealtimeLicences{}.granularity.gif_quadwords);
    CHECK(!some.licences->path1_direct);
    CHECK(!some.licences->vif1_bulk_unpack);

    const Options none = *parse({"--realtime", "--licences", "none", "demo.elf"});
    CHECK(none.licences->lookahead == MachineBuilder::default_window);
    CHECK(none.licences->granularity.gif_quadwords == PlayableSettings{}.granularity.gif_quadwords);
    CHECK(parse({"--realtime", "--licences", "all", "demo.elf"})->licences->path1_direct);
    CHECK(!parse({"--realtime", "demo.elf"})->licences);

    CHECK(parse({"--licences", "steps", "demo.elf"}).error() == 1); // Without --realtime
    CHECK(parse({"--realtime", "--licences", "speed", "demo.elf"}).error() == 2);
    CHECK(parse({"--realtime", "--licences", "span", "demo.elf"})->licences->vif1_span_cycles ==
          RealtimeLicences::span_cycles);
    CHECK(
        parse({"--realtime", "--licences", "span=8192", "demo.elf"})->licences->vif1_span_cycles ==
        8192);
    CHECK(parse({"--realtime", "--licences", "span=", "demo.elf"}).error() == 2);
    const Options waits = *parse({"--realtime", "--licences", "polls,idle", "demo.elf"});
    CHECK(waits.licences->call_polls);
    CHECK(waits.licences->spinning_threads);
    CHECK(!waits.licences->fast_outer_products);
    CHECK(parse({"--realtime", "--licences", "outer", "demo.elf"})->licences->fast_outer_products);
    CHECK(parse({"--realtime", "--licences", "flags", "demo.elf"})->licences->lazy_vu_flags);
    CHECK(!waits.licences->lazy_vu_flags);
    CHECK(parse({"--realtime", "--licences", "overlap", "demo.elf"})->licences->overlap);
    CHECK(!waits.licences->overlap);
    CHECK(!none.licences->call_polls);
    CHECK(!none.licences->spinning_threads);
}

TEST_CASE("options: realtime's steps") {
    const auto options =
        parse({"--realtime", "--quanta", "vif1=64,gif=32,catch-up=word", "demo.elf"});
    REQUIRE(options);
    REQUIRE(options->quanta);
    CHECK(options->quanta->vif1_words == 64);
    CHECK(options->quanta->gif_quadwords == 32);
    CHECK(options->quanta->vu1_catch_up_each_word);
    CHECK(options->quanta->path1_quadwords == RealtimeLicences{}.granularity.path1_quadwords);

    CHECK(parse({"--quanta", "vif1=64", "demo.elf"}).error() == 1); // Without --realtime
    CHECK(parse({"--realtime", "--quanta", "vif1=0", "demo.elf"}).error() == 2);
    CHECK(parse({"--realtime", "--quanta", "vif2=8", "demo.elf"}).error() == 2);
}

TEST_CASE("options: mistakes are refused") {
    CHECK(parse({}).error() == 2);
    CHECK(parse({"--window"}).error() == 2);                 // No program
    CHECK(parse({"--frobnicate", "demo.elf"}).error() == 2); // No such option
    CHECK(parse({"demo.elf", "--disc"}).error() == 2);       // No value
    CHECK(parse({"--disc", "a.iso", "--disc", "b.iso", "demo.elf"}).error() == 2);
    CHECK(parse({"--lookahead", "0", "demo.elf"}).error() == 2);
    CHECK(parse({"--lookahead", "512x", "demo.elf"}).error() == 2);
    CHECK(parse({"--press", "cross", "demo.elf"}).error() == 2);
    CHECK(parse({"--press", "nose@100", "demo.elf"}).error() == 2);
    CHECK(parse({"--stick", "left:300,0@1+1", "demo.elf"}).error() == 2);
    CHECK(parse({"--screenshots", "menu@0", "demo.elf"}).error() == 2);
    CHECK(parse({"--milestone-frame", "Loaded", "soon", "out.ppm", "demo.elf"}).error() == 2);
    CHECK(parse({"demo.elf", "many"}).error() == 2);
    CHECK(parse({"--help"}).error() == 0);
}

TEST_CASE("options: --target takes a port, and needs a BIOS") {
    const auto options = parse({"--bios", "bios.bin", "--target", "19779"});
    REQUIRE(options);
    CHECK(options->target_port == 19779);
    CHECK_FALSE(parse({"demo.elf", "--target", "19779"}));
    CHECK_FALSE(parse({"--bios", "bios.bin", "--target", "70000"}));
}
