#include "common/log.h"
#include "machine/elf.h"
#include "machine/ps2.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

// Runs real assembled programs through the whole machine. tests/ee/programs/harness.inc defines
// how they report, and scripts/build-test-programs builds them.

namespace {

constexpr u32 result_address = 0x00200000;
constexpr u32 result_passed = 0x600D;
constexpr u32 result_failed = 0x0BAD;
constexpr u64 cycle_limit = 10'000'000;
constexpr u64 cycles_per_check = 10'000;

std::vector<u8> read_program(const std::string& name) {
    const std::filesystem::path path =
        std::filesystem::path{PS2_TEST_PROGRAM_DIR} / (name + ".elf");
    std::ifstream file{path, std::ios::binary};
    return {std::istreambuf_iterator<char>{file}, {}};
}

class CapturedConsole {
public:
    CapturedConsole() {
        logging::set_sink([this](logging::Level, std::string_view tag, std::string_view message) {
            if (tag == "console") {
                lines.emplace_back(message);
            }
        });
    }

    ~CapturedConsole() { logging::set_sink({}); }

    std::vector<std::string> lines;
};

} // namespace

namespace {

// Loads a program and runs it until it reports a result.
u32 run_program(Ps2& ps2, const std::string& name) {
    const std::vector<u8> program = read_program(name);
    REQUIRE_FALSE(program.empty());

    const auto image = load_elf(program, ps2.bus);
    REQUIRE(image.has_value());
    ps2.ee.state().jump_to(image->entry);

    u32 result = 0;
    for (u64 cycles = cycles_per_check; cycles <= cycle_limit && result == 0;
         cycles += cycles_per_check) {
        ps2.machine.run_until(cycles * ticks_per_ee_cycle);
        result = ps2.bus.read<u32>(result_address);
    }
    return result;
}

} // namespace

TEST_CASE("EE test programs pass") {
    const std::string name = GENERATE("alu", "memory", "mmi", "fpu", "exceptions", "tlb", "timer",
                                      "gs", "draw", "scene");
    // In the playable emulator's four domains, and in the reference's one.
    const Ps2Layout layout = GENERATE(Ps2Layout::Domains, Ps2Layout::Reference);
    INFO(name << (layout == Ps2Layout::Reference ? ", in the reference's two domains" : ", in four domains"));

    CapturedConsole console;
    Ps2 ps2 = make_ps2({}, MachineBuilder::default_window, layout);
    REQUIRE(ps2.machine.domains() == (layout == Ps2Layout::Reference ? 2 : 4));

    const u32 result = run_program(ps2, name);

    INFO("failed check at source line " << ps2.bus.read<u32>(result_address + 4));
    CHECK(result == result_passed);
    CHECK(result != result_failed);
    CHECK(console.lines == std::vector<std::string>{"PASS"});
}

TEST_CASE("the draw program paints the expected scene") {
    constexpr u32 width = 4;
    constexpr u32 background = 0x80301000;

    Ps2 ps2 = make_ps2();
    REQUIRE(run_program(ps2, "draw") == result_passed);

    const auto pixel = [&](u32 x, u32 y) {
        return ps2.gs.vram().read_pixel(Psm::Ct32, 0, width, x, y);
    };

    CHECK(pixel(250, 250) == background);

    // The triangle's corners are pure, and its middle mixes all three.
    CHECK((pixel(128, 24) & 0xFF) > 0xE0);
    CHECK(((pixel(36, 216) >> 8) & 0xFF) > 0xE0);
    CHECK(((pixel(216, 216) >> 16) & 0xFF) > 0xE0);

    const u32 middle = pixel(128, 150);
    CHECK((middle & 0xFF) > 0x20);
    CHECK(((middle >> 8) & 0xFF) > 0x20);
    CHECK(((middle >> 16) & 0xFF) > 0x20);

    // The textured sprite sits on top, smoothly filtered from a 2x2 texture.
    CHECK(pixel(8, 8) == 0x800000FF);
    CHECK(pixel(87, 8) == 0x8000FF00);
    CHECK(pixel(8, 87) == 0x80FF0000);
    CHECK((pixel(87, 87) & 0x00F0F0F0) == 0x00F0F0F0);

    const u32 center = pixel(48, 48);
    CHECK((center & 0xFF) > 0x60);
    CHECK(((center >> 8) & 0xFF) > 0x60);
    CHECK(((center >> 16) & 0xFF) > 0x60);
}

TEST_CASE("frames match their stored hashes") {
    // These were recorded after checking each frame by eye. A change here means pixels changed.
    const auto [name, expected] = GENERATE(table<std::string, u64>({
        {"draw", 0x1F1A1452D3334FA1},
        {"scene", 0x1EFA6E28666C6B3E},
    }));
    INFO(name);

    Ps2 ps2 = make_ps2();
    REQUIRE(run_program(ps2, name) == result_passed);

    CHECK(hash_frame(ps2.gs.current_frame()) == expected);
}

TEST_CASE("a program gives the same results on any number of threads") {
    const std::string name = GENERATE("scene", "draw", "timer");
    INFO(name);

    struct Outcome {
        u64 frame;
        u64 ram;
        Tick time;
        u32 pc;

        bool operator==(const Outcome&) const = default;
    };
    const auto run_with = [&](std::size_t threads) {
        Ps2 ps2 = make_ps2();
        ps2.machine.set_threads(threads);
        REQUIRE(run_program(ps2, name) == result_passed);
        u64 ram = 14695981039346656037ULL;
        for (const u8 byte : ps2.ram.bytes()) {
            ram = (ram ^ byte) * 1099511628211ULL;
        }
        return Outcome{hash_frame(ps2.gs.current_frame()), ram, ps2.machine.latest_time(),
                       ps2.ee.state().pc};
    };

    const Outcome alone = run_with(0);
    for (const std::size_t threads : {1, 2, 3}) {
        INFO(threads << " threads");
        CHECK(run_with(threads) == alone);
    }
}

TEST_CASE("a program gives the same results wherever its runs stop") {
    const std::string name = GENERATE("scene", "timer");
    INFO(name);

    // How far the program got by `end`, run in steps of `step` cycles.
    const auto run_to = [&](Tick end, u64 step, std::size_t threads) {
        Ps2 ps2 = make_ps2();
        ps2.machine.set_threads(threads);
        const std::vector<u8> program = read_program(name);
        const auto image = load_elf(program, ps2.bus);
        REQUIRE(image.has_value());
        ps2.ee.state().jump_to(image->entry);
        for (Tick time = step * ticks_per_ee_cycle; time < end; time += step * ticks_per_ee_cycle) {
            ps2.machine.run_until(time);
        }
        ps2.machine.run_until(end);
        u64 ram = 14695981039346656037ULL;
        for (const u8 byte : ps2.ram.bytes()) {
            ram = (ram ^ byte) * 1099511628211ULL;
        }
        return std::pair{ram, hash_frame(ps2.gs.current_frame())};
    };

    constexpr Tick end = 2'000'000 * ticks_per_ee_cycle;
    const auto whole = run_to(end, 2'000'000, 0);
    for (const u64 step : {u64{997}, u64{10'007}, u64{65'536}}) {
        INFO("steps of " << step);
        CHECK(run_to(end, step, 0) == whole);
        CHECK(run_to(end, step, 3) == whole);
    }
}
