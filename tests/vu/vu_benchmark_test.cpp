#include "sim/scheduler.h"
#include "vu/vector_unit.h"
#include "vu/vu_core.h"

#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <utility>
#include <vector>

// How fast VU1 runs a typical microprogram, in host time per instruction pair. It's hidden from
// the normal run; run it with
//
//     build/release/tests/ps2_tests "[benchmark]"
//
// and profile the profile preset's build the same way.

namespace {

constexpr u32 lower_nop = 0x8000033C;
constexpr u32 upper_nop = 0x000002FF;
constexpr u32 flag_end = 1u << 30;
constexpr u32 xyzw = 0xFu << 21;

constexpr u32 iaddiu(u32 it, u32 is, u32 value) {
    return (0x08u << 25) | (it << 16) | (is << 11) | value;
}
constexpr u32 isubiu(u32 it, u32 is, u32 value) {
    return (0x09u << 25) | (it << 16) | (is << 11) | value;
}
constexpr u32 ibne(u32 it, u32 is, u32 offset) {
    return (0x29u << 25) | (it << 16) | (is << 11) | (offset & 0x7FF);
}
constexpr u32 lq(u32 ft, u32 is, u32 offset) {
    return xyzw | (ft << 16) | (is << 11) | offset;
}
constexpr u32 sq(u32 fs, u32 it, u32 offset) {
    return (0x01u << 25) | xyzw | (it << 16) | (fs << 11) | offset;
}
// ACC = fs * ft.bc, and ACC += fs * ft.bc, with bc as 0 to 3 for x to w.
constexpr u32 mula_bc(u32 fs, u32 ft, u32 bc) {
    return xyzw | (ft << 16) | (fs << 11) | (0x1BC + bc);
}
constexpr u32 madda_bc(u32 fs, u32 ft, u32 bc) {
    return xyzw | (ft << 16) | (fs << 11) | (0x0BC + bc);
}
// fd = ACC + fs * ft.bc
constexpr u32 madd_bc(u32 fd, u32 fs, u32 ft, u32 bc) {
    return xyzw | (ft << 16) | (fs << 11) | (fd << 6) | (0x08 + bc);
}

void put(Memory& memory, u32 address, u32 value) {
    std::memcpy(memory.bytes().data() + address, &value, sizeof(value));
}

constexpr u32 one = 0x3F800000;
constexpr u32 half = 0x3F000000;

} // namespace

namespace {

void run_transform_benchmark(bool jit) {
    constexpr u32 vertices = 256;
    constexpr u32 passes = 2000;

    Scheduler scheduler;
    VectorUnits units;
    VuCore core{scheduler, units, 1};
    core.use_jit(jit);

    // Transforms each vertex by the matrix in VF10 to VF13, from data memory onto itself.
    const std::vector<std::pair<u32, u32>> program = {
        {lq(1, 1, 0), mula_bc(10, 1, 0)},  // 0: load, ACC = row 0 * x
        {lower_nop, madda_bc(11, 1, 1)},   // 1: ACC += row 1 * y
        {lower_nop, madda_bc(12, 1, 2)},   // 2: ACC += row 2 * z
        {lower_nop, madd_bc(2, 13, 1, 3)}, // 3: VF2 = ACC + row 3 * w
        {isubiu(3, 3, 1), upper_nop},      // 4: count down
        {sq(2, 1, 0), upper_nop},          // 5: store
        {iaddiu(1, 1, 1), upper_nop},      // 6: next vertex
        {ibne(3, 0, 0x7F8), upper_nop},    // 7: back to 0
        {lower_nop, upper_nop},            // 8: delay slot
        {lower_nop, upper_nop | flag_end}, // 9
        {lower_nop, upper_nop},            // 10
    };
    for (std::size_t i = 0; i < program.size(); ++i) {
        put(units.vu1().code(), static_cast<u32>(i * 8), program[i].first);
        put(units.vu1().code(), static_cast<u32>(i * 8 + 4), program[i].second);
    }

    VuRegisters& registers = units.vu1().registers();
    for (u32 row = 0; row < 4; ++row) {
        registers.vf[10 + row] = {half, one, half, one};
    }

    u64 pairs = 0;
    const auto started = std::chrono::steady_clock::now();
    for (u32 pass = 0; pass < passes; ++pass) {
        for (u32 vertex = 0; vertex < vertices; ++vertex) {
            for (u32 lane = 0; lane < 4; ++lane) {
                put(units.vu1().data(), vertex * 16 + lane * 4, one);
            }
        }
        registers.vi[1] = 0;
        registers.vi[3] = static_cast<u16>(vertices);

        core.start(0);
        scheduler.run_until(scheduler.now() + (vertices * 9 + 16) * ticks_per_ee_cycle);
        REQUIRE_FALSE(core.running());
        pairs += vertices * 9 + 2;
    }
    const std::chrono::duration<double, std::nano> spent =
        std::chrono::steady_clock::now() - started;

    std::printf("VU1%s: %.1f ns per instruction pair, over %llu pairs\n", jit ? " compiled" : "",
                spent.count() / static_cast<double>(pairs), static_cast<unsigned long long>(pairs));
}

} // namespace

TEST_CASE("VU: how fast VU1 runs a vertex transform", "[.benchmark]") {
    for (const bool exact : {true, false}) {
        use_exact_vu_floats(exact);
        std::printf("%s floats:\n", exact ? "exact" : "fast");
        run_transform_benchmark(false);
        run_transform_benchmark(true);
    }
    use_exact_vu_floats(true);
}
