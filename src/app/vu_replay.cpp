// Runs a VU probe's microprograms through the emulator's VU1, writing VU1's data memory after each
// in the same form tests/hardware/vu_probe.c does on a real PS2, so the two can be compared.
//
// usage: vu-replay [--jit] [--fast-floats] <programs> <output>
//
// In place of the PS2's EE cycles from start to stop, each case reports the VU's own: its pairs,
// and the cycles it stalled.

#include "sim/scheduler.h"
#include "vu/vector_unit.h"
#include "vu/vu_arithmetic.h"
#include "vu/vu_core.h"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <iterator>
#include <print>
#include <string_view>
#include <vector>

int main(int argc, char** argv) {
    bool jit = false;
    bool fast = false;
    std::vector<const char*> paths;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg{argv[i]};
        if (arg == "--jit") {
            jit = true;
        } else if (arg == "--fast-floats") {
            fast = true;
        } else {
            paths.push_back(argv[i]);
        }
    }
    if (paths.size() != 2) {
        std::println(stderr, "usage: vu-replay [--jit] [--fast-floats] <programs> <output>");
        return 64;
    }
    use_exact_vu_floats(!fast);

    std::ifstream in{paths[0], std::ios::binary};
    const std::vector<char> bytes{std::istreambuf_iterator<char>{in}, {}};
    if (bytes.size() < 16 || std::memcmp(bytes.data(), "VUPROBE1", 8) != 0) {
        std::println(stderr, "vu-replay: no programs in {}", paths[0]);
        return 1;
    }
    u32 cases = 0;
    std::memcpy(&cases, bytes.data() + 8, 4);
    std::size_t at = 16;

    std::ofstream out{paths[1], std::ios::binary};
    for (u32 n = 0; n < cases; ++n) {
        u32 header[4];
        std::memcpy(header, bytes.data() + at, sizeof(header));
        at += sizeof(header);

        // A unit of its own each time, as the PS2's is reset before each: VU0 when the header's
        // last word has bit 0 set, VU1 otherwise.
        const u32 index = (header[3] & 1) != 0 ? 0 : 1;
        Scheduler scheduler;
        VectorUnits units;
        VuCore core{scheduler, units, index};
        core.use_jit(jit);
        VectorUnit& vu1 = index == 0 ? units.vu0() : units.vu1();
        const auto load = [&](std::span<u8> memory, u32 size) {
            std::fill(memory.begin(), memory.end(), u8{0});
            std::memcpy(memory.data(), bytes.data() + at, std::min<std::size_t>(size, memory.size()));
            at += (size + 15) & ~15u;
        };
        load(vu1.code().bytes(), header[1]);
        load(vu1.data().bytes(), header[2]);

        const u64 before = vu1.registers().cycle;
        core.start(header[0] * 8);
        Tick until = 0;
        while (core.running() && until < 100'000'000 * ticks_per_ee_cycle) {
            until += 100'000 * ticks_per_ee_cycle;
            scheduler.run_until(until);
        }
        if (core.running()) {
            std::println(stderr, "vu-replay: case {} never stopped", n);
        }
        const u64 cycles[2] = {vu1.registers().cycle - before, 0};
        out.write(reinterpret_cast<const char*>(cycles), sizeof(cycles));
        // VU0's 4 KB padded to VU1's 16, as the probe sends them.
        std::vector<u8> memory(16384, 0);
        const auto data = vu1.data().bytes();
        std::memcpy(memory.data(), data.data(), std::min(data.size(), memory.size()));
        out.write(reinterpret_cast<const char*>(memory.data()), static_cast<std::streamsize>(memory.size()));
    }
    return 0;
}
