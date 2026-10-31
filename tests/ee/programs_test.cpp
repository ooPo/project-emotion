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

TEST_CASE("EE test programs pass") {
    const std::string name =
        GENERATE("alu", "memory", "mmi", "fpu", "exceptions", "tlb", "timer", "gs");
    INFO(name);

    const std::vector<u8> program = read_program(name);
    REQUIRE_FALSE(program.empty());

    CapturedConsole console;
    Ps2 ps2 = make_ps2();

    const auto image = load_elf(program, ps2.bus);
    REQUIRE(image.has_value());
    ps2.ee.state().jump_to(image->entry);

    u32 result = 0;
    for (u64 cycles = cycles_per_check; cycles <= cycle_limit && result == 0;
         cycles += cycles_per_check) {
        ps2.machine.run_until(cycles * ticks_per_ee_cycle);
        result = ps2.bus.read<u32>(result_address);
    }

    INFO("failed check at source line " << ps2.bus.read<u32>(result_address + 4));
    CHECK(result == result_passed);
    CHECK(result != result_failed);
    CHECK(console.lines == std::vector<std::string>{"PASS"});
}
