#include "bus/bus.h"
#include "ee/ee_interpreter.h"
#include "vu/vector_unit.h"

#include <catch2/catch_test_macros.hpp>
#include <initializer_list>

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
        interpreter.run(state, code.size());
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

TEST_CASE("control registers reach VU0's special registers") {
    VectorUnits units;

    for (const u32 reg : {reg_status, reg_r, reg_i, reg_q, reg_cmsar0}) {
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

    CHECK_THROWS_AS(cpu.run({0x4A000000}), EeFault);
}
