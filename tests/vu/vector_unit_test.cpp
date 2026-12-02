#include "bus/bus.h"
#include "ee/ee_interpreter.h"
#include "vu/vector_unit.h"

#include <array>
#include <catch2/catch_test_macros.hpp>
#include <functional>
#include <initializer_list>
#include <vector>

namespace {

constexpr u32 reg_status = 16;
constexpr u32 reg_r = 20;
constexpr u32 reg_i = 21;
constexpr u32 reg_q = 22;
constexpr u32 reg_cmsar0 = 27;
constexpr u32 reg_fbrst = 28;
constexpr u32 reg_vpu_stat = 29;

constexpr u32 one_float = 0x3F800000;

constexpr u32 cop2(u32 rs, u32 rt, u32 rd) {
    return (0x12u << 26) | (rs << 21) | (rt << 16) | (rd << 11);
}

constexpr u32 qmfc2(u32 rt, u32 vf) {
    return cop2(1, rt, vf);
}

constexpr u32 cfc2(u32 rt, u32 reg) {
    return cop2(2, rt, reg);
}

constexpr u32 qmtc2(u32 rt, u32 vf) {
    return cop2(5, rt, vf);
}

constexpr u32 ctc2(u32 rt, u32 reg) {
    return cop2(6, rt, reg);
}

class Cpu {
public:
    Cpu() {
        bus.map_memory(0, ram, Bus::Access::ReadWrite);
        vu.map(bus);
        state.cop0[cop0::status] = cop0::status_cu2;
        state.jump_to(0xA0100000);
    }

    void run(std::initializer_list<u32> code) {
        u32 address = 0x00100000;
        for (const u32 word : code) {
            bus.write<u32>(address, word);
            address += 4;
        }
        // An instruction at a time, each with its wait, as an uncached load's.
        for (std::size_t i = 0; i < code.size(); ++i) {
            interpreter.run(state, 1);
            if (state.stall != 0) {
                interpreter.run(state, state.stall);
            }
        }
    }

    Memory ram{4 * 1024 * 1024};
    Bus bus;
    VectorUnits vu;
    EeState state;
    EeInterpreter interpreter{bus, &vu};
};

} // namespace

TEST_CASE("VF00 and VI00 hold their constants") {
    VectorUnit unit{VuConfig::vu0()};

    unit.write_float(0, {1, 2, 3, 4});
    unit.write_integer(0, 5);

    CHECK(unit.registers().vf[0] == VuVector{0, 0, 0, one_float});
    CHECK(unit.registers().vi[0] == 0);
}

TEST_CASE("the two units differ by their memory sizes") {
    VectorUnits units;

    CHECK(units.vu0().code().size() == 4096);
    CHECK(units.vu0().data().size() == 4096);
    CHECK(units.vu1().code().size() == 16384);
    CHECK(units.vu1().data().size() == 16384);
}

TEST_CASE("both units appear on the bus") {
    Bus bus;
    VectorUnits units;
    units.map(bus);

    bus.write<u32>(VectorUnits::vu0_data_address, 0x12);
    bus.write<u32>(VectorUnits::vu1_code_address + 0x3000, 0x34);

    CHECK(units.vu0().data().bytes()[0] == 0x12);
    CHECK(units.vu1().code().bytes()[0x3000] == 0x34);
}

TEST_CASE("control registers below 16 are VU0's integers") {
    VectorUnits units;

    units.write_control(3, 0x12345);

    CHECK(units.vu0().registers().vi[3] == 0x2345);
    CHECK(units.read_control(3) == 0x2345);
}

// As our console keeps them (scripts/fpu-probe --set vu0-control).
TEST_CASE("VU0's control registers keep only their own bits, and 24 to 27 are 28 to 31") {
    VectorUnits units;

    units.write_control(16, 0xFFFFFFFF);
    CHECK(units.read_control(16) == 0xFC0); // The sticky flags
    units.write_control(18, 0xFFFFFFFF);
    CHECK(units.read_control(18) == 0x00FFFFFF);
    units.write_control(20, 0xFFFFFFFF);
    CHECK(units.read_control(20) == 0x007FFFFF);
    units.write_control(19, 0xFFFFFFFF);
    CHECK(units.read_control(19) == 0x2E20);

    units.write_control(24, 0xC0C); // FBRST, by its other number
    CHECK(units.read_control(28) == 0xC0C);
    units.write_control(28, 0x12345678); // Resets VU1, so its two enables go
    CHECK(units.read_control(24) == 0x008);
    units.write_control(28, 0x101); // Forced breaks show in VPU_STAT, until a reset
    CHECK(units.read_control(25) == 0x808);
    units.write_control(28, 0x202);
    CHECK(units.read_control(29) == 0);

    units.write_control(27, 0x12345678); // The one start address, which 27 only holds
    CHECK(units.read_control(31) == 0x5678);
}

TEST_CASE("control registers reach VU0's special registers") {
    VectorUnits units;

    for (const u32 reg : {reg_r, reg_i, reg_q, reg_cmsar0}) { // The status's bits are above
        units.write_control(reg, 0x100 + reg);
        CHECK(units.read_control(reg) == 0x100 + reg);
    }
}

TEST_CASE("the MAC flags and VPU-STAT are read-only") {
    VectorUnits units;

    units.write_control(17, 0xFF);
    units.write_control(reg_vpu_stat, 0xFF);

    CHECK(units.read_control(17) == 0);
    CHECK(units.read_control(reg_vpu_stat) == 0);
}

TEST_CASE("FBRST keeps its enables and acts on its other bits") {
    VectorUnits units;
    units.write_control(3, 7);
    units.vu1().registers().vi[3] = 8;

    SECTION("the enables read back") {
        units.write_control(reg_fbrst, 0x0C0C);
        CHECK(units.read_control(reg_fbrst) == 0x0C0C);
    }
    SECTION("break and reset read as zero") {
        units.write_control(reg_fbrst, 0x0303);
        CHECK(units.read_control(reg_fbrst) == 0);
    }
    SECTION("each reset affects one unit") {
        units.write_control(reg_fbrst, 1u << 1);
        CHECK(units.vu0().registers().vi[3] == 0);
        CHECK(units.vu1().registers().vi[3] == 8);

        units.write_control(reg_fbrst, 1u << 9);
        CHECK(units.vu1().registers().vi[3] == 0);
    }
}

TEST_CASE("qmtc2 and qmfc2 move 128 bits") {
    Cpu cpu;
    cpu.state.gpr[3].words = {1, 2, 3, 4};

    cpu.run({qmtc2(3, 5), qmfc2(4, 5)});

    CHECK(cpu.vu.vu0().registers().vf[5] == VuVector{1, 2, 3, 4});
    CHECK(cpu.state.gpr[4].words == std::array<u32, 4>{1, 2, 3, 4});
}

TEST_CASE("qmfc2 to r0 is ignored") {
    Cpu cpu;

    cpu.run({qmfc2(0, 0)});

    CHECK(cpu.state.gpr[0].dwords[0] == 0);
}

TEST_CASE("ctc2 and cfc2 move control registers") {
    Cpu cpu;
    cpu.state.gpr[3].dwords[0] = 0x80000000;

    cpu.run({ctc2(3, reg_i), cfc2(4, reg_i)});

    CHECK(cpu.state.gpr[4].dwords[0] == 0xFFFFFFFF80000000);
}

TEST_CASE("lqc2 and sqc2 move VF registers through memory") {
    Cpu cpu;
    cpu.state.gpr[2].dwords[0] = 0xFFFFFFFFA0200000;
    cpu.bus.write<u32>(0x00200008, 0xABCD);

    cpu.run({
        (0x36u << 26) | (2u << 21) | (7u << 16) | 3,    // LQC2 $vf7, 3($2)
        (0x3Eu << 26) | (2u << 21) | (7u << 16) | 0x10, // SQC2 $vf7, 16($2)
    });

    CHECK(cpu.vu.vu0().registers().vf[7][2] == 0xABCD);
    CHECK(cpu.bus.read<u32>(0x00200018) == 0xABCD);
}

TEST_CASE("bc2 branches on VU0 being idle") {
    Cpu cpu;

    cpu.run({(0x12u << 26) | (8u << 21) | 3, 0});

    CHECK(cpu.state.pc == 0xA0100010);
}

TEST_CASE("COP2 needs CU2") {
    Cpu cpu;
    cpu.state.cop0[cop0::status] = 0;

    cpu.run({qmfc2(4, 5)});

    CHECK(((cpu.state.cop0[cop0::cause] >> 2) & 31) == 11);
    CHECK(((cpu.state.cop0[cop0::cause] >> 28) & 3) == 2);
}

TEST_CASE("an interpreter without vector units faults clearly") {
    Memory ram{4 * 1024 * 1024};
    Bus bus;
    bus.map_memory(0, ram, Bus::Access::ReadWrite);
    bus.write<u32>(0x00100000, qmfc2(4, 5));

    EeState state;
    state.cop0[cop0::status] = cop0::status_cu2;
    state.jump_to(0xA0100000);

    EeInterpreter interpreter{bus};

    CHECK_THROWS_AS(interpreter.run(state, 1), EeFault);
}

TEST_CASE("macro instructions stop with a clear message") {
    Cpu cpu;

    CHECK_THROWS_AS(cpu.run({0x4A00003A}), EeFault); // Reserved
}

namespace {

// Encodings below come from the real assembler.
constexpr u32 vnop = 0x4A0002FF;
constexpr u32 viswr_x = 0x4B0113FF; // VISWR.x $vi1, ($vi2)
constexpr u32 vilwr_x = 0x4B0113FE; // VILWR.x $vi1, ($vi2)
constexpr u32 viadd = 0x4A0520F0;   // VIADD $vi3, $vi4, $vi5
constexpr u32 visub = 0x4A0520F1;   // VISUB $vi3, $vi4, $vi5
constexpr u32 viaddi = 0x4A032172;  // VIADDI $vi3, $vi4, 5
constexpr u32 viand = 0x4A0520F4;   // VIAND $vi3, $vi4, $vi5
constexpr u32 vior = 0x4A0520F5;    // VIOR $vi3, $vi4, $vi5
constexpr u32 vmove = 0x4BE1133C;   // VMOVE.xyzw $vf1, $vf2
constexpr u32 vmr32 = 0x4BE1133D;   // VMR32.xyzw $vf1, $vf2
constexpr u32 vmfir = 0x4BE113FD;   // VMFIR.xyzw $vf1, $vi2
constexpr u32 vmtir_x = 0x4A0113FC; // VMTIR $vi1, $vf2x
constexpr u32 vlqi = 0x4BE1137C;    // VLQI.xyzw $vf1, ($vi2++)
constexpr u32 vsqi = 0x4BE20B7D;    // VSQI.xyzw $vf1, ($vi2++)
constexpr u32 vlqd = 0x4BE1137E;    // VLQD.xyzw $vf1, (--$vi2)
constexpr u32 vsqd = 0x4BE20B7F;    // VSQD.xyzw $vf1, (--$vi2)

constexpr u32 dest_x_only(u32 raw) {
    return (raw & ~(15u << 21)) | (8u << 21);
}

} // namespace

TEST_CASE("VU0 data addresses count quadwords") {
    VectorUnits units;

    units.write_vu0_data(2, 3, 0xABCD);

    CHECK(units.vu0().data().bytes()[2 * 16 + 3 * 4] == 0xCD);
    CHECK(units.read_vu0_data(2, 3) == 0xABCD);
}

TEST_CASE("VU0's data addresses wrap at 4 KB") {
    VectorUnits units;

    units.write_vu0_data(0x101, 0, 0x55);

    CHECK(units.read_vu0_data(1, 0) == 0x55);
}

TEST_CASE("the window reaches VU1's float registers") {
    VectorUnits units;

    units.write_vu0_data(0x400 + 3, 2, 0x1234);

    CHECK(units.vu1().registers().vf[3][2] == 0x1234);
    CHECK(units.read_vu0_data(0x400 + 3, 2) == 0x1234);
}

TEST_CASE("the window can't change VF00") {
    VectorUnits units;

    units.write_vu0_data(0x400, 3, 0);

    CHECK(units.vu1().registers().vf[0][3] == 0x3F800000);
}

TEST_CASE("the window reaches VU1's integer registers") {
    VectorUnits units;

    units.write_vu0_data(0x421, 0, 0x7777);

    CHECK(units.vu1().registers().vi[1] == 0x7777);
    CHECK(units.read_vu0_data(0x421, 0) == 0x7777);
    CHECK(units.read_vu0_data(0x421, 1) == 0);
}

TEST_CASE("the window reaches VU1's special registers") {
    VectorUnits units;

    units.write_vu0_data(0x434, 0, 1);
    units.write_vu0_data(0x435, 0, 2);
    units.write_vu0_data(0x436, 0, 3);
    units.write_vu0_data(0x437, 0, 4);

    const VuRegisters& vu1 = units.vu1().registers();
    CHECK(vu1.r == 1);
    CHECK(vu1.i == 2);
    CHECK(vu1.q == 3);
    CHECK(vu1.p == 4);
}

TEST_CASE("reserved window slots read as zero") {
    VectorUnits units;

    units.write_vu0_data(0x433, 0, 9);

    CHECK(units.read_vu0_data(0x433, 0) == 0);
}

TEST_CASE("the kernel's VISWR loop clears VU1's integers") {
    VectorUnits units;
    units.vu1().registers().vi[1] = 0x1234;

    VuRegisters& vu0 = units.vu0().registers();
    vu0.vi[1] = 0;
    vu0.vi[2] = 0x421;

    CHECK(units.execute_macro(viswr_x));

    CHECK(units.vu1().registers().vi[1] == 0);
}

TEST_CASE("vilwr and viswr move integers") {
    VectorUnits units;
    VuRegisters& vu0 = units.vu0().registers();
    vu0.vi[1] = 0xBEEF;
    vu0.vi[2] = 4;

    units.execute_macro(viswr_x);
    CHECK(units.read_vu0_data(4, 0) == 0xBEEF);

    vu0.vi[1] = 0;
    units.execute_macro(vilwr_x);
    CHECK(vu0.vi[1] == 0xBEEF);
}

TEST_CASE("vilwr with several fields ORs x, y and z, and takes w only alone") {
    // As a PS2 does (scripts/vu-probe's integer-loads suites): the address is read once.
    const auto vilwr = [](u32 dest, u32 it, u32 is) {
        return 0x4A0003FEu | dest << 21 | it << 16 | is << 11;
    };
    VectorUnits units;
    VuRegisters& vu0 = units.vu0().registers();
    const std::array<u32, 4> fields{0xAB0001, 0xCD0002, 0xEF0004, 0x128000};
    for (u32 lane = 0; lane < 4; ++lane) {
        units.write_vu0_data(4, lane, fields[lane]);
    }
    const auto load = [&](u32 dest) {
        vu0.vi[1] = 0;
        vu0.vi[2] = 4;
        units.execute_macro(vilwr(dest, 1, 2));
        return vu0.vi[1];
    };
    CHECK(load(0b1000) == 0x0001);
    CHECK(load(0b0001) == 0x8000);
    CHECK(load(0b1100) == 0x0003);
    CHECK(load(0b1001) == 0x0001);
    CHECK(load(0b0011) == 0x0004);
    CHECK(load(0b0111) == 0x0006);
    CHECK(load(0b1111) == 0x0007);

    // Into the register it takes its address from: x's 1 doesn't move y's address.
    vu0.vi[2] = 4;
    units.execute_macro(vilwr(0b1100, 2, 2));
    CHECK(vu0.vi[2] == 0x0003);
}

TEST_CASE("integer arithmetic stays in 16 bits") {
    VectorUnits units;
    VuRegisters& vu0 = units.vu0().registers();
    vu0.vi[4] = 0xFFFF;
    vu0.vi[5] = 2;

    units.execute_macro(viadd);
    CHECK(vu0.vi[3] == 1);

    units.execute_macro(visub);
    CHECK(vu0.vi[3] == 0xFFFD);

    units.execute_macro(viaddi);
    CHECK(vu0.vi[3] == 4);

    units.execute_macro(viand);
    CHECK(vu0.vi[3] == 2);

    units.execute_macro(vior);
    CHECK(vu0.vi[3] == 0xFFFF);
}

TEST_CASE("moves follow dest") {
    VectorUnits units;
    VuRegisters& vu0 = units.vu0().registers();
    vu0.vf[2] = {1, 2, 3, 4};
    vu0.vf[1] = {9, 9, 9, 9};

    SECTION("all fields") {
        units.execute_macro(vmove);
        CHECK(vu0.vf[1] == VuVector{1, 2, 3, 4});
    }
    SECTION("x only") {
        units.execute_macro(dest_x_only(vmove));
        CHECK(vu0.vf[1] == VuVector{1, 9, 9, 9});
    }
    SECTION("vmr32 rotates") {
        units.execute_macro(vmr32);
        CHECK(vu0.vf[1] == VuVector{2, 3, 4, 1});
    }
}

TEST_CASE("vmfir and vmtir convert between register files") {
    VectorUnits units;
    VuRegisters& vu0 = units.vu0().registers();

    vu0.vi[2] = 0xFFFF;
    units.execute_macro(vmfir);
    CHECK(vu0.vf[1][0] == 0xFFFFFFFF);

    vu0.vf[2][0] = 0x12345;
    units.execute_macro(vmtir_x);
    CHECK(vu0.vi[1] == 0x2345);
}

TEST_CASE("load and store increment after, and decrement before") {
    VectorUnits units;
    VuRegisters& vu0 = units.vu0().registers();

    vu0.vf[1] = {1, 2, 3, 4};
    vu0.vi[2] = 8;

    units.execute_macro(vsqi);
    CHECK(vu0.vi[2] == 9);
    CHECK(units.read_vu0_data(8, 3) == 4);

    vu0.vf[1] = {};
    units.execute_macro(vsqd);
    CHECK(vu0.vi[2] == 8);
    CHECK(units.read_vu0_data(8, 3) == 0);

    units.write_vu0_data(8, 1, 0x77);
    units.execute_macro(vlqi);
    CHECK(vu0.vi[2] == 9);
    CHECK(vu0.vf[1][1] == 0x77);

    units.execute_macro(vlqd);
    CHECK(vu0.vi[2] == 8);
}

TEST_CASE("vnop does nothing") {
    VectorUnits units;

    CHECK(units.execute_macro(vnop));
}

TEST_CASE("unimplemented macro instructions report themselves") {
    VectorUnits units;

    CHECK_FALSE(units.execute_macro(0x4A00003A)); // Reserved
}

TEST_CASE("VU: with VU1 in another domain, the EE reads it in step and changes it later") {
    constexpr u32 vi_window = 0x420;
    constexpr u32 vpu_stat = 29;
    constexpr u32 vu1_busy = 1u << 8;

    VectorUnits units;
    int synchronized = 0;
    std::vector<std::function<void()>> posted;
    units.busy = [](u32 unit) { return unit == 1; };
    units.share_vu1({
        .synchronize =
            [&](const std::function<void()>& action) {
                ++synchronized;
                action();
            },
        .write_window =
            [&](u32 quadword, u32 lane, u32 value) {
                posted.push_back([&units, quadword, lane, value] {
                    units.write_vu1_window(quadword, lane, value);
                });
            },
        .start = [](u32) {},
        .reset = [] {},
    });

    units.vu1().registers().vi[1] = 7;
    CHECK(units.read_vu0_data(vi_window + 1, 0) == 7);
    CHECK((units.read_control(vpu_stat) & vu1_busy) != 0);
    CHECK(synchronized == 2);

    units.write_vu0_data(vi_window + 2, 0, 9);
    CHECK(units.vu1().registers().vi[2] == 0);

    for (const auto& change : posted) {
        change();
    }
    CHECK(units.vu1().registers().vi[2] == 9);
}

TEST_CASE("a reset through FBRST clears the enables three pairs of EE instructions late") {
    VectorUnits units;

    // On an 8-byte boundary: still set five instructions on, cleared at the sixth.
    units.write_control(28, 0xE0E, 0x1000);
    CHECK(units.read_control(28, 0x1004) == 0xC0C);
    CHECK(units.read_control(28, 0x1014) == 0xC0C);
    CHECK(units.read_control(28, 0x1018) == 0);
    // A word past one: four and five.
    units.write_control(28, 0xE0E, 0x2004);
    CHECK(units.read_control(28, 0x2014) == 0xC0C);
    units.write_control(28, 0xE0E, 0x2004);
    CHECK(units.read_control(28, 0x2018) == 0);
    // A reset of VU1 alone leaves VU0's enables and shows its own late.
    units.write_control(28, 0xE0C, 0x3000);
    CHECK(units.read_control(28, 0x3008) == 0xC0C);
    CHECK(units.read_control(28, 0x3020) == 0x00C);
}
