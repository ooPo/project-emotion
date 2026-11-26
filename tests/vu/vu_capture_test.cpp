#include "machine/machine.h"
#include "sim/port.h"
#include "vu/vector_unit.h"
#include "vu/vu_arithmetic.h"
#include "vu/vu_capture.h"
#include "vu/vu_core.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <optional>
#include <vector>

// Games' VU1 programs, captured as they started (src/vu/vu_capture.h), run through the
// interpreter and the JIT, which must leave everything the same: registers, flags, data memory,
// what XGKICK sent, and the cycle. PS2EMU_VU_CAPTURES names a folder of captures, searched
// through; without it, this skips. scripts/vu-captures makes them from the benchmark's scenes.

namespace {

// Takes what VU1 sends down PATH1 as soon as it comes.
struct Path1 {
    Input<u128> input;
    std::vector<u128> quadwords;
};

struct Ran {
    VuRegisters registers;
    std::vector<u8> data;
    std::vector<u128> kicked;
    bool ended = false;
};

Ran replay(const VuCapture& capture, bool jit, bool short_bursts) {
    MachineBuilder m;
    auto& units = m.add<VectorUnits>();
    auto& core = m.add<VuCore>(units, 1u);
    auto& path1 = m.add<Path1>();
    m.connect(core.gif_output, path1.input, "gif.path1", 16);
    Machine machine = m.build();
    path1.input.set_on_data([&path1] {
        while (const auto quadword = path1.input.try_pop()) {
            path1.quadwords.push_back(*quadword);
        }
    });

    VectorUnit& unit = units.vu1();
    std::memcpy(unit.code().bytes().data(), capture.code.data(),
                std::min(capture.code.size(), unit.code().size()));
    std::memcpy(unit.data().bytes().data(), capture.data.data(),
                std::min(capture.data.size(), unit.data().size()));
    unit.registers() = capture.registers;
    core.use_jit(jit);
    core.set_tops(capture.top, capture.itop);
    Scheduler& scheduler = machine.scheduler();
    if (short_bursts) {
        // As a VIF writing as it goes cuts them, a few cycles at a time.
        core.next_write = [&scheduler]() -> std::optional<Tick> {
            const u64 cycles = 1 + (scheduler.now() / ticks_per_ee_cycle) % 5;
            return scheduler.now() + cycles * ticks_per_ee_cycle;
        };
    }
    core.start(capture.pc);
    constexpr Tick step = 100'000 * ticks_per_ee_cycle;
    // Until the program ends, or for 2 million cycles, as some wait on what the game writes,
    // which isn't here; then until what its last XGKICK sends has gone, or for a while after:
    // a packet may go on into what the game's next program writes, and PATH1 reads on round
    // data memory until it ends.
    Tick until = step;
    for (; core.running() && until < 20 * step; until += step) {
        scheduler.run_until(until);
    }
    for (const Tick ended = until; core.kicking() && until < ended + 2 * step; until += step) {
        scheduler.run_until(until);
    }

    Ran ran;
    ran.registers = unit.registers();
    const auto data = unit.data().bytes();
    ran.data.assign(data.begin(), data.end());
    ran.kicked = path1.quadwords;
    ran.ended = !core.running();
    return ran;
}

void check_same(const Ran& a, const Ran& b) {
    CHECK(a.ended == b.ended);
    const VuRegisters& x = a.registers;
    const VuRegisters& y = b.registers;
    for (u32 reg = 0; reg < 32; ++reg) {
        INFO("VF" << reg);
        CHECK(x.vf[reg] == y.vf[reg]);
    }
    CHECK(x.vi == y.vi);
    CHECK(x.acc == y.acc);
    CHECK(x.q == y.q);
    CHECK(x.p == y.p);
    CHECK(x.i == y.i);
    CHECK(x.status == y.status);
    CHECK(x.mac == y.mac);
    CHECK(x.clipping == y.clipping);
    CHECK(x.tpc == y.tpc);
    CHECK(x.cycle == y.cycle); // The same stalls
    CHECK(a.data == b.data);
    REQUIRE(a.kicked.size() == b.kicked.size());
    for (std::size_t i = 0; i < a.kicked.size(); ++i) {
        INFO("kicked quadword " << i);
        CHECK(std::memcmp(&a.kicked[i], &b.kicked[i], sizeof(u128)) == 0);
    }
}

} // namespace

TEST_CASE("games' VU1 programs run the same compiled as interpreted") {
    const char* folder = std::getenv("PS2EMU_VU_CAPTURES");
    if (folder == nullptr) {
        SKIP("PS2EMU_VU_CAPTURES names no folder of captures");
    }
    std::vector<std::filesystem::path> paths;
    for (const auto& entry : std::filesystem::recursive_directory_iterator{folder}) {
        if (entry.path().extension() == ".vucap") {
            paths.push_back(entry.path());
        }
    }
    std::ranges::sort(paths);
    REQUIRE(!paths.empty());

    const bool exact = GENERATE(true, false);
    const bool short_bursts = GENERATE(false, true);
    use_exact_vu_floats(exact);
    INFO((exact ? "exact" : "fast") << " floats, " << (short_bursts ? "short" : "whole")
                                    << " bursts");
    for (const auto& path : paths) {
        INFO(path.string());
        const std::optional<VuCapture> capture = read_vu_capture(path);
        REQUIRE(capture);
        check_same(replay(*capture, false, short_bursts), replay(*capture, true, short_bursts));
    }
    use_exact_vu_floats(true);
}
