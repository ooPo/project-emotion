#include "machine/ps2.h"

#include <array>
#include <bit>
#include <catch2/catch_test_macros.hpp>
#include <initializer_list>
#include <utility>
#include <vector>

namespace {

constexpr u32 lower_nop = 0x8000033C;
constexpr u32 upper_nop = 0x000002FF;
constexpr u32 flag_end = 1u << 30;
constexpr u32 flag_load_i = 1u << 31;

constexpr u32 lower_group = 0x40u << 25;
constexpr u32 xyzw = 0xFu << 21;

constexpr u32 iaddiu(u32 it, u32 is, u32 value) {
    return (0x08u << 25) | (it << 16) | (is << 11) | value;
}

constexpr u32 lq(u32 ft, u32 is, u32 offset) {
    return xyzw | (ft << 16) | (is << 11) | offset;
}

constexpr u32 sq(u32 fs, u32 it, u32 offset) {
    return (0x01u << 25) | xyzw | (it << 16) | (fs << 11) | offset;
}

constexpr u32 b(u32 offset) {
    return (0x20u << 25) | (offset & 0x7FF);
}

constexpr u32 bal(u32 it, u32 offset) {
    return (0x21u << 25) | (it << 16) | (offset & 0x7FF);
}

constexpr u32 ibne(u32 it, u32 is, u32 offset) {
    return (0x29u << 25) | (it << 16) | (is << 11) | (offset & 0x7FF);
}

constexpr u32 isubiu(u32 it, u32 is, u32 value) {
    return (0x09u << 25) | (it << 16) | (is << 11) | value;
}

constexpr u32 fcset(u32 value) {
    return (0x11u << 25) | value;
}

constexpr u32 fcand(u32 value) {
    return (0x12u << 25) | value;
}

constexpr u32 xtop(u32 it) {
    return lower_group | (it << 16) | 0x6BC;
}

constexpr u32 esadd(u32 fs) {
    return lower_group | (fs << 11) | 0x73C;
}

constexpr u32 mfp(u32 ft) {
    return lower_group | xyzw | (ft << 16) | 0x67C;
}

constexpr u32 divide(u32 fs, u32 ft) {
    return lower_group | (ft << 16) | (fs << 11) | 0x3BC;
}

constexpr u32 add(u32 fd, u32 fs, u32 ft) {
    return xyzw | (ft << 16) | (fs << 11) | (fd << 6) | 0x28;
}

constexpr u32 addi(u32 fd, u32 fs) {
    return xyzw | (fs << 11) | (fd << 6) | 0x22;
}

constexpr u32 addq(u32 fd, u32 fs) {
    return xyzw | (fs << 11) | (fd << 6) | 0x20;
}

constexpr u32 add_x(u32 fd, u32 fs, u32 ft) {
    return (0x8u << 21) | (ft << 16) | (fs << 11) | (fd << 6) | 0x28;
}

constexpr u32 fmand(u32 it, u32 is) {
    return (0x1Au << 25) | (it << 16) | (is << 11);
}

constexpr u32 waitp() {
    return lower_group | 0x7BF;
}

constexpr u32 xgkick(u32 is) {
    return lower_group | (is << 11) | 0x6FC;
}

constexpr u32 one = 0x3F800000;
constexpr u32 two = 0x40000000;
constexpr u32 three = 0x40400000;
constexpr u32 four = 0x40800000;

using Pair = std::pair<u32, u32>;

struct Rig {
    void run(std::initializer_list<Pair> program) { run(std::vector<Pair>{program}); }

    void run(const std::vector<Pair>& program) {
        u32 address = VectorUnits::vu1_code_address;
        for (const auto& [lower, upper] : program) {
            ps2.bus.write<u32>(address, lower);
            ps2.bus.write<u32>(address + 4, upper);
            address += 8;
        }
        ps2.vu1_core.start(0);
        ps2.machine.run_until(100'000 * ticks_per_ee_cycle);
    }

    VuRegisters& registers() { return ps2.vector_units.vu1().registers(); }

    Ps2 ps2 = make_ps2();
};

} // namespace

TEST_CASE("VU: a program stops one pair after the E bit") {
    Rig rig;

    rig.run({{iaddiu(1, 0, 5), upper_nop | flag_end},
             {iaddiu(2, 0, 6), upper_nop},
             {iaddiu(3, 0, 7), upper_nop}});

    CHECK(rig.registers().vi[1] == 5);
    CHECK(rig.registers().vi[2] == 6);
    CHECK(rig.registers().vi[3] == 0);
    CHECK_FALSE(rig.ps2.vu1_core.running());
    CHECK(rig.registers().tpc == 2);
}

TEST_CASE("VU: a program runs the upper instruction through the shared arithmetic") {
    Rig rig;
    rig.registers().vf[1] = {one, one, one, one};
    rig.registers().vf[2] = {one, two, three, one};

    rig.run({{lower_nop, add(3, 1, 2) | flag_end}, {lower_nop, upper_nop}});

    CHECK(rig.registers().vf[3][0] == two);
    CHECK(rig.registers().vf[3][1] == three);
}

TEST_CASE("VU: an upper instruction sees the register before a load beside it") {
    Rig rig;
    rig.ps2.bus.write<u32>(VectorUnits::vu1_data_address, four);
    rig.registers().vf[1] = {one, 0, 0, 0};

    rig.run({{lq(1, 0, 0), add(2, 1, 1) | flag_end}, {lower_nop, upper_nop}});

    CHECK(rig.registers().vf[2][0] == two);
    CHECK(rig.registers().vf[1][0] == four);
}

TEST_CASE("VU: a store sees the register before the upper instruction beside it") {
    Rig rig;
    rig.registers().vf[1] = {one, 0, 0, 0};

    rig.run({{sq(1, 0, 0), add(1, 1, 1) | flag_end}, {lower_nop, upper_nop}});

    CHECK(rig.ps2.bus.read<u32>(VectorUnits::vu1_data_address) == one);
    CHECK(rig.registers().vf[1][0] == two);
}

TEST_CASE("VU: the upper instruction wins when both write one register") {
    Rig rig;
    rig.ps2.bus.write<u32>(VectorUnits::vu1_data_address, four);
    rig.registers().vf[1] = {one, 0, 0, 0};

    rig.run({{lq(2, 0, 0), add(2, 1, 1) | flag_end}, {lower_nop, upper_nop}});

    CHECK(rig.registers().vf[2][0] == two);
}

TEST_CASE("VU: the I bit loads the lower word as a float") {
    Rig rig;
    rig.registers().vf[1] = {one, 0, 0, 0};

    rig.run({{two, upper_nop | flag_load_i},
             {lower_nop, addi(2, 1) | flag_end},
             {lower_nop, upper_nop}});

    CHECK(rig.registers().i == two);
    CHECK(rig.registers().vf[2][0] == three);
}

TEST_CASE("VU: a branch runs its delay slot") {
    Rig rig;

    rig.run({{b(2), upper_nop},
             {iaddiu(1, 0, 1), upper_nop},
             {iaddiu(2, 0, 2), upper_nop},
             {iaddiu(3, 0, 3), upper_nop | flag_end},
             {lower_nop, upper_nop}});

    CHECK(rig.registers().vi[1] == 1);
    CHECK(rig.registers().vi[2] == 0);
    CHECK(rig.registers().vi[3] == 3);
}

TEST_CASE("VU: an integer branch can loop") {
    Rig rig;

    rig.run({{iaddiu(1, 0, 10), upper_nop},
             {isubiu(1, 1, 1), upper_nop},
             {iaddiu(2, 2, 3), upper_nop},
             {ibne(0, 1, 0x7FD), upper_nop},
             {lower_nop, upper_nop},
             {lower_nop, upper_nop | flag_end},
             {lower_nop, upper_nop}});

    CHECK(rig.registers().vi[1] == 0);
    CHECK(rig.registers().vi[2] == 30);
}

TEST_CASE("VU: a link saves the address after the delay slot") {
    Rig rig;

    rig.run({{bal(15, 1), upper_nop},
             {lower_nop, upper_nop},
             {lower_nop, upper_nop},
             {lower_nop, upper_nop | flag_end},
             {lower_nop, upper_nop}});

    CHECK(rig.registers().vi[15] == 2);
}

TEST_CASE("VU: the clip flag instructions test a mask") {
    Rig rig;

    rig.run({{fcset(0x000040), upper_nop},
             {fcand(0x000040), upper_nop | flag_end},
             {lower_nop, upper_nop}});

    CHECK(rig.registers().vi[1] == 1);
}

TEST_CASE("VU: the EFU's result reaches a register through P") {
    Rig rig;
    rig.registers().vf[1] = {one, one, 0, 0};

    rig.run({{esadd(1), upper_nop},
             {waitp(), upper_nop},
             {mfp(2), upper_nop | flag_end},
             {lower_nop, upper_nop}});

    CHECK(rig.registers().vf[2][0] == two);
}

TEST_CASE("VU: EEXP and EATANxy add their last term after their constant, as a PS2 does") {
    // A console's results (experiments/2026-12-02/efu). EEXP adds E1 x to E5 x^5, the one, then
    // E6 x^6; EATAN its first seven terms, pi/4, then the eighth. With the constant added last
    // of all, each of these is some steps off.
    constexpr u32 eexp_x = lower_group | (1u << 11) | 0x7FE;
    constexpr u32 eatanxy = lower_group | (1u << 11) | 0x77C;
    const auto result = [](u32 instruction, u32 x, u32 y) {
        Rig rig;
        rig.registers().vf[1] = {x, y, 0, 0};
        rig.run({{instruction, upper_nop},
                 {waitp(), upper_nop},
                 {mfp(2), upper_nop | flag_end},
                 {lower_nop, upper_nop}});
        return rig.registers().vf[2][0];
    };

    CHECK(result(eexp_x, 0x3F800000, 0) == 0x3EBC5ABF); // EEXP(1)
    CHECK(result(eexp_x, 0x3F200000, 0) == 0x3F0906E7); // EEXP(5/8)
    CHECK(result(eexp_x, 0x3F600000, 0) == 0x3ED56EFA); // EEXP(7/8)
    // t = (y - x) / (y + x) is -3/4, where the series nearly cancels pi/4, and 1/4.
    CHECK(result(eatanxy, 0x3FE00000, 0x3E800000) == 0x3E114D7F);
    CHECK(result(eatanxy, 0x3F400000, 0x3FA00000) == 0x3F83E363);
}

TEST_CASE("VU: P changes only when the EFU finishes, so MFP before then sees the old one") {
    Rig rig;
    rig.registers().vf[1] = {one, one, 0, 0};
    rig.registers().p = one;

    // ESADD takes 11 cycles; MFP two pairs later still gets 1.0, and after WAITP, 2.0.
    rig.run({{esadd(1), upper_nop},
             {lower_nop, upper_nop},
             {mfp(2), upper_nop},
             {waitp(), upper_nop},
             {mfp(3), upper_nop | flag_end},
             {lower_nop, upper_nop}});

    CHECK(rig.registers().vf[2][0] == one);
    CHECK(rig.registers().vf[3][0] == two);
}

TEST_CASE("VU: WAITP lets go a cycle before the EFU's latency, as a PS2 does") {
    Rig rig;
    rig.registers().vf[1] = {one, one, 0, 0};
    const u64 before = rig.registers().cycle;

    // ESADD takes 11 cycles. On a PS2, ESADD and WAITP take exactly 11, so the pair after WAITP
    // is the twelfth, and MFP there sees the new P: 13 cycles in all with the end's two pairs.
    rig.run({{esadd(1), upper_nop},
             {waitp(), upper_nop},
             {mfp(2), upper_nop | flag_end},
             {lower_nop, upper_nop}});

    CHECK(rig.registers().vf[2][0] == two);
    CHECK(rig.registers().cycle - before == 13);
}

TEST_CASE("VU: on VU0 the EFU's instructions take no time, as a PS2's don't") {
    // vu0-hazards: a round of ESADD and WAITP takes its two pairs and no more on VU0.
    Ps2 ps2 = make_ps2();
    VuRegisters& registers = ps2.vector_units.vu0().registers();
    registers.vf[1] = {one, one, 0, 0};
    const std::vector<Pair> program{{esadd(1), upper_nop},
                                    {waitp(), upper_nop},
                                    {mfp(2), upper_nop | flag_end},
                                    {lower_nop, upper_nop}};
    u32 address = VectorUnits::vu0_code_address;
    for (const auto& [lower, upper] : program) {
        ps2.bus.write<u32>(address, lower);
        ps2.bus.write<u32>(address + 4, upper);
        address += 8;
    }
    const u64 before = registers.cycle;
    ps2.vu0_core.start(0);
    ps2.machine.run_until(100'000 * ticks_per_ee_cycle);

    CHECK(registers.vf[2][0] == two);
    CHECK(registers.cycle - before == 4);
}

TEST_CASE("VU: Q changes seven cycles after DIV, so software can pipeline its divisions") {
    Rig rig;
    rig.registers().q = one;
    rig.registers().vf[1] = {four, 0, 0, 0};
    rig.registers().vf[2] = {two, 0, 0, 0};
    rig.registers().vf[3] = {one, 0, 0, 0};

    // Q = 4 / 2 lands at the seventh pair; ADDQ before then adds the old 1.0, and after, 2.0.
    std::vector<Pair> program = {{divide(1, 2), upper_nop}, {lower_nop, addq(4, 3)}};
    for (int pair = 0; pair < 5; ++pair) {
        program.push_back({lower_nop, upper_nop});
    }
    program.push_back({lower_nop, addq(5, 3) | flag_end});
    program.push_back({lower_nop, upper_nop});
    rig.run(program);

    CHECK(rig.registers().vf[4][0] == two);
    CHECK(rig.registers().vf[5][0] == three);
}

TEST_CASE("VU: the flag tests see the arithmetic's flags four cycles late") {
    Rig rig;
    rig.registers().vf[1] = {0, 0, 0, 0};
    rig.registers().vi[2] = 0xFFFF;

    // ADD.x of zero sets MAC's X zero bit (8). FMAND in the next pair still sees the flags from
    // before it; four pairs on, it sees them.
    rig.run({{lower_nop, add_x(3, 1, 1)},
             {fmand(1, 2), upper_nop},
             {lower_nop, upper_nop},
             {lower_nop, upper_nop},
             {fmand(4, 2), upper_nop | flag_end},
             {lower_nop, upper_nop}});

    CHECK(rig.registers().vi[1] == 0);
    CHECK(rig.registers().vi[4] == 8);
}

TEST_CASE("VU: a flag test after a long wait sees the last flags from before it") {
    Rig rig;
    rig.registers().vf[1] = {0, 0, 0, 0};
    rig.registers().vf[4] = {four, 0, 0, 0};
    rig.registers().vf[5] = {two, 0, 0, 0};
    rig.registers().vi[2] = 0xFFFF;

    // The second DIV waits for the first, so its pair ends at cycle 8, and the pair two after
    // it at 10: eight cycles after the ADD's, whose place in a history of eight it would take.
    // FMAND then, at cycle 10, sees the flags of the last pair to end by cycle 7, the ADD's.
    rig.run({{divide(4, 5), upper_nop},
             {lower_nop, add_x(3, 1, 1)},
             {divide(4, 5), upper_nop},
             {lower_nop, upper_nop},
             {lower_nop, upper_nop},
             {fmand(1, 2), upper_nop | flag_end},
             {lower_nop, upper_nop}});

    CHECK(rig.registers().vi[1] == 8);
}

TEST_CASE("VU: an upper instruction beside DIV uses the old Q") {
    Rig rig;
    rig.registers().q = one;
    rig.registers().vf[1] = {four, 0, 0, 0};
    rig.registers().vf[2] = {two, 0, 0, 0};
    rig.registers().vf[3] = {one, 0, 0, 0};

    rig.run({{divide(1, 2), addq(4, 3) | flag_end}, {lower_nop, upper_nop}});

    CHECK(rig.registers().vf[4][0] == two);
    CHECK(rig.registers().q == two);
}

TEST_CASE("VU: XGKICK sends a GIF packet from data memory to the GS") {
    Rig rig;
    std::vector<std::pair<u8, u64>> writes;
    rig.ps2.gif.on_gs_write = [&](u8 address, u64 value) { writes.emplace_back(address, value); };
    rig.ps2.gif.on_gs_writes = {}; // One at a time, to the callback above

    // One loop of one A+D register, with EOP.
    const u32 data = VectorUnits::vu1_data_address + 16;
    rig.ps2.bus.write<u64>(data, 0x1000000000008001);
    rig.ps2.bus.write<u64>(data + 8, 0xE);
    rig.ps2.bus.write<u64>(data + 16, 0x1234);
    rig.ps2.bus.write<u64>(data + 24, 0x42);

    rig.run(
        {{iaddiu(1, 0, 1), upper_nop}, {xgkick(1), upper_nop | flag_end}, {lower_nop, upper_nop}});

    REQUIRE(writes.size() == 1);
    CHECK(writes[0].first == 0x42);
    CHECK(writes[0].second == 0x1234);
    CHECK_FALSE(rig.ps2.vu1_core.kicking());
}

TEST_CASE("VU: XTOP reads what the VIF last set") {
    Rig rig;
    rig.ps2.vu1_core.set_tops(0x123, 0);

    rig.run({{xtop(1), upper_nop | flag_end}, {lower_nop, upper_nop}});

    CHECK(rig.registers().vi[1] == 0x123);
}

TEST_CASE("VU: CMSAR1 starts VU1, and VPU_STAT shows it running") {
    Rig rig;
    const u32 code = VectorUnits::vu1_code_address + 16;
    rig.ps2.bus.write<u32>(code, iaddiu(1, 0, 9));
    rig.ps2.bus.write<u32>(code + 4, upper_nop | flag_end);
    rig.ps2.bus.write<u32>(code + 8, lower_nop);
    rig.ps2.bus.write<u32>(code + 12, upper_nop);

    rig.ps2.vector_units.write_control(31, 2);
    CHECK((rig.ps2.vector_units.read_control(29) & (1u << 8)) != 0);

    rig.ps2.machine.run_until(1000 * ticks_per_ee_cycle);

    CHECK(rig.registers().vi[1] == 9);
    CHECK((rig.ps2.vector_units.read_control(29) & (1u << 8)) == 0);
}

TEST_CASE("VU: VCALLMS starts VU0, which BC2 can see") {
    Ps2 ps2 = make_ps2();
    ps2.bus.write<u32>(VectorUnits::vu0_code_address, iaddiu(1, 0, 9));
    ps2.bus.write<u32>(VectorUnits::vu0_code_address + 4, upper_nop | flag_end);
    ps2.bus.write<u32>(VectorUnits::vu0_code_address + 8, lower_nop);
    ps2.bus.write<u32>(VectorUnits::vu0_code_address + 12, upper_nop);

    CHECK(ps2.vector_units.execute_macro(0x4A000038));
    CHECK(ps2.vector_units.vu0_busy());

    ps2.machine.run_until(1000 * ticks_per_ee_cycle);

    CHECK(ps2.vector_units.vu0().registers().vi[1] == 9);
    CHECK_FALSE(ps2.vector_units.vu0_busy());
}

TEST_CASE("VU: an interlocking COP2 transfer waits for VU0's microprogram to end") {
    // A microprogram that idles for 50 pairs, then sets VI1, and an EE program that starts it
    // and at once reads VI1, with and without the interlock.
    constexpr u32 idle_pairs = 50;
    constexpr u32 program = 0x00100000;
    constexpr u32 vcallms_0 = 0x4A000038;
    constexpr u32 cfc2_vi1 = 0x48400000 | (1u << 11); // CFC2 rt, vi1
    constexpr u32 interlock = 1;
    constexpr u32 spin = 0x1000FFFF;

    for (const bool interlocking : {false, true}) {
        Ps2 ps2 = make_ps2();
        for (u32 pair = 0; pair < idle_pairs; ++pair) {
            ps2.bus.write<u32>(VectorUnits::vu0_code_address + pair * 8, lower_nop);
            ps2.bus.write<u32>(VectorUnits::vu0_code_address + pair * 8 + 4, upper_nop);
        }
        const u32 last = VectorUnits::vu0_code_address + idle_pairs * 8;
        ps2.bus.write<u32>(last, iaddiu(1, 0, 9));
        ps2.bus.write<u32>(last + 4, upper_nop | flag_end);
        ps2.bus.write<u32>(last + 8, lower_nop);
        ps2.bus.write<u32>(last + 12, upper_nop);

        ps2.bus.write<u32>(program, vcallms_0);
        ps2.bus.write<u32>(program + 4, cfc2_vi1 | (3u << 16) | (interlocking ? interlock : 0));
        ps2.bus.write<u32>(program + 8, spin);
        ps2.bus.write<u32>(program + 12, 0);
        EeState& state = ps2.ee.state();
        state.cop0[cop0::status] |= cop0::status_cu2;
        state.jump_to(program);

        ps2.machine.run_until(2000 * ticks_per_ee_cycle);

        // Interlocked, it sees the result; without, VI1 as it was when the program had only just
        // been started.
        CHECK(state.gpr[3].words[0] == (interlocking ? 9u : 0u));
        CHECK(ps2.vector_units.vu0().registers().vi[1] == 9);
    }
}

TEST_CASE(
    "VU: a program reads as running until its last pair's cycle, not its last burst's start") {
    // As vpu-stat-probe measured: 512 pairs started by VCALLMS keep VU0 busy for about 515
    // cycles on a PS2.
    Ps2 ps2 = make_ps2();
    constexpr u32 pairs = 512;
    for (u32 pair = 0; pair < pairs; ++pair) {
        ps2.bus.write<u32>(VectorUnits::vu0_code_address + pair * 8, lower_nop);
        ps2.bus.write<u32>(VectorUnits::vu0_code_address + pair * 8 + 4,
                           pair == pairs - 2 ? upper_nop | flag_end : upper_nop);
    }
    CHECK(ps2.vector_units.execute_macro(0x4A000038)); // VCALLMS 0

    u32 busy = 0;
    while (busy < 2 * pairs && ps2.vector_units.vu0_busy()) {
        ++busy;
        ps2.machine.run_until(busy * ticks_per_ee_cycle);
    }
    CHECK(busy >= pairs);
    CHECK(busy <= pairs + 4);
}

TEST_CASE("VU: VCALLMS starts VU0 at the EE's time, however far the EE has run ahead") {
    // The EE runs well ahead of the other devices between accesses to them. COP2 isn't a bus
    // access, so a program started from it would otherwise begin back where the devices were,
    // and be over by the time the EE next looked.
    constexpr u32 program = 0x00100000;
    constexpr u32 lead = 2000;
    constexpr u32 vcallms_0 = 0x4A000038;
    constexpr u32 cfc2_vpu_stat = 0x48400000 | (3u << 16) | (29u << 11);
    constexpr u32 spin = 0x1000FFFF;

    Ps2 ps2 = make_ps2();
    for (u32 pair = 0; pair < 100; ++pair) {
        ps2.bus.write<u32>(VectorUnits::vu0_code_address + pair * 8, lower_nop);
        ps2.bus.write<u32>(VectorUnits::vu0_code_address + pair * 8 + 4,
                           pair == 98 ? upper_nop | flag_end : upper_nop);
    }
    for (u32 i = 0; i < lead; ++i) {
        ps2.bus.write<u32>(program + i * 4, 0); // NOP
    }
    // VCALLMS, then a read of INTC's I_STAT, which brings the devices up to the EE, then VPU_STAT.
    const std::array<u32, 6> tail = {vcallms_0,
                                     0x3C051001 /* lui $5, 0x1001 */,
                                     0x8CA4F000 /* lw $4, -0x1000($5) */,
                                     cfc2_vpu_stat,
                                     spin,
                                     0};
    for (u32 i = 0; i < tail.size(); ++i) {
        ps2.bus.write<u32>(program + (lead + i) * 4, tail[i]);
    }
    EeState& state = ps2.ee.state();
    state.cop0[cop0::status] |= cop0::status_cu2;
    state.jump_to(program);

    ps2.machine.run_until((lead + 50) * ticks_per_ee_cycle);

    CHECK((state.gpr[3].words[0] & 1) != 0); // VU0 still busy, a few cycles after its start
}
