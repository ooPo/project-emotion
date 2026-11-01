#include "bus/bus.h"
#include "ee/ee_interpreter.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <initializer_list>
#include <memory>

namespace {

constexpr u32 code_base = 0x00100000;
constexpr u32 data_base = 0x00200000;
constexpr u32 data_reg = 2; // Holds data_base in tests that use memory

constexpr u32 i_type(u32 opcode, u32 rs, u32 rt, u32 immediate) {
    return (opcode << 26) | (rs << 21) | (rt << 16) | (immediate & 0xFFFF);
}

constexpr u32 r_type(u32 funct, u32 rs, u32 rt, u32 rd, u32 sa = 0) {
    return (rs << 21) | (rt << 16) | (rd << 11) | (sa << 6) | funct;
}

constexpr u32 regimm(u32 kind, u32 rs, u32 immediate) {
    return i_type(0x01, rs, kind, immediate);
}

constexpr u32 nop = 0;
constexpr u32 spin = i_type(0x04, 0, 0, 0xFFFF);

constexpr u32 addiu(u32 rt, u32 rs, u32 value) {
    return i_type(0x09, rs, rt, value);
}

// Runs hand-assembled code from reset state, with kuseg unmapped.
class Cpu {
public:
    Cpu() {
        bus.map_memory(0, ram, Bus::Access::ReadWrite);
        state.jump_to(code_base);
        state.gpr[data_reg].dwords[0] = data_base;
    }

    void run(std::initializer_list<u32> code) {
        u32 address = code_base;
        for (const u32 word : code) {
            bus.write<u32>(address, word);
            address += 4;
        }
        interpreter.run(state, code.size());
    }

    u64 reg(u32 index) const { return state.gpr[index].dwords[0]; }
    void set(u32 index, u64 value) { state.gpr[index].dwords[0] = value; }

    Memory ram{4 * 1024 * 1024};
    Bus bus;
    EeState state;
    EeInterpreter interpreter{bus};
};

} // namespace

TEST_CASE("addiu sign-extends its 32-bit result") {
    Cpu cpu;

    cpu.run({addiu(3, 0, 0xFFFF)});

    CHECK(cpu.reg(3) == 0xFFFFFFFFFFFFFFFF);
}

TEST_CASE("word results wrap at 32 bits") {
    Cpu cpu;
    cpu.set(3, 0x7FFFFFFF);

    cpu.run({addiu(4, 3, 1)});

    CHECK(cpu.reg(4) == 0xFFFFFFFF80000000);
}

TEST_CASE("r0 stays zero") {
    Cpu cpu;

    cpu.run({addiu(0, 0, 5), i_type(0x0F, 0, 0, 0x1234)});

    CHECK(cpu.state.gpr[0].dwords[0] == 0);
}

TEST_CASE("64-bit writes keep the upper half") {
    Cpu cpu;
    cpu.state.gpr[3].dwords[1] = 0xABCD;

    cpu.run({addiu(3, 0, 1)});

    CHECK(cpu.state.gpr[3].dwords[1] == 0xABCD);
}

TEST_CASE("logical immediates zero-extend") {
    Cpu cpu;
    cpu.set(3, 0xFFFFFFFFFFFF0000);

    cpu.run({i_type(0x0D, 3, 4, 0xFFFF), i_type(0x0C, 3, 5, 0xFFFF)});

    CHECK(cpu.reg(4) == 0xFFFFFFFFFFFFFFFF);
    CHECK(cpu.reg(5) == 0);
}

TEST_CASE("shifts treat word and doubleword operands correctly") {
    Cpu cpu;
    cpu.set(3, 0x80000000);
    cpu.set(4, 0xFFFFFFFF80000000);

    cpu.run({
        r_type(0x02, 0, 3, 5, 4), // SRL ignores the upper word
        r_type(0x03, 0, 4, 6, 4), // SRA
        r_type(0x00, 0, 3, 7, 1), // SLL drops the top bit
        r_type(0x3F, 0, 4, 8, 0), // DSRA32
        r_type(0x3C, 0, 3, 9, 0), // DSLL32
    });

    CHECK(cpu.reg(5) == 0x08000000);
    CHECK(cpu.reg(6) == 0xFFFFFFFFF8000000);
    CHECK(cpu.reg(7) == 0);
    CHECK(cpu.reg(8) == 0xFFFFFFFFFFFFFFFF);
    CHECK(cpu.reg(9) == 0x8000000000000000);
}

TEST_CASE("variable shifts mask their amount") {
    Cpu cpu;
    cpu.set(3, 33);
    cpu.set(4, 1);

    cpu.run({r_type(0x04, 3, 4, 5), r_type(0x14, 3, 4, 6)});

    CHECK(cpu.reg(5) == 2);
    CHECK(cpu.reg(6) == u64{1} << 33);
}

TEST_CASE("comparisons honour signedness") {
    Cpu cpu;
    cpu.set(3, 0xFFFFFFFFFFFFFFFF);
    cpu.set(4, 1);

    cpu.run({
        r_type(0x2A, 3, 4, 5), r_type(0x2B, 3, 4, 6),
        i_type(0x0B, 4, 7, 0xFFFF), // SLTIU compares against a sign-extended immediate
    });

    CHECK(cpu.reg(5) == 1);
    CHECK(cpu.reg(6) == 0);
    CHECK(cpu.reg(7) == 1);
}

TEST_CASE("movz and movn copy on their condition") {
    Cpu cpu;
    cpu.set(3, 7);
    cpu.set(4, 0);
    cpu.set(5, 1);

    cpu.run({r_type(0x0A, 3, 4, 6), r_type(0x0A, 3, 5, 7), r_type(0x0B, 3, 5, 8)});

    CHECK(cpu.reg(6) == 7);
    CHECK(cpu.reg(7) == 0);
    CHECK(cpu.reg(8) == 7);
}

TEST_CASE("mult also writes rd") {
    Cpu cpu;
    cpu.set(3, 0xFFFFFFFFFFFFFFFE); // -2
    cpu.set(4, 0x40000000);

    cpu.run({r_type(0x18, 3, 4, 5)});

    CHECK(cpu.reg(5) == 0xFFFFFFFF80000000);
    CHECK(cpu.state.lo.dwords[0] == 0xFFFFFFFF80000000);
    CHECK(cpu.state.hi.dwords[0] == 0xFFFFFFFFFFFFFFFF);
}

TEST_CASE("multu treats words as unsigned") {
    Cpu cpu;
    cpu.set(3, 0xFFFFFFFFFFFFFFFF);
    cpu.set(4, 0xFFFFFFFFFFFFFFFF);

    cpu.run({r_type(0x19, 3, 4, 0)});

    CHECK(cpu.state.lo.dwords[0] == 1);
    CHECK(cpu.state.hi.dwords[0] == 0xFFFFFFFFFFFFFFFE);
}

TEST_CASE("div gives a truncated quotient and a remainder with the dividend's sign") {
    Cpu cpu;
    cpu.set(3, 0xFFFFFFFFFFFFFFF9); // -7
    cpu.set(4, 2);

    cpu.run({r_type(0x1A, 3, 4, 0)});

    CHECK(cpu.state.lo.dwords[0] == 0xFFFFFFFFFFFFFFFD);
    CHECK(cpu.state.hi.dwords[0] == 0xFFFFFFFFFFFFFFFF);
}

TEST_CASE("division never traps") {
    Cpu cpu;

    SECTION("by zero") {
        cpu.set(3, 5);
        cpu.run({r_type(0x1A, 3, 0, 0)});
        CHECK(cpu.state.lo.dwords[0] == 0xFFFFFFFFFFFFFFFF);
        CHECK(cpu.state.hi.dwords[0] == 5);
    }
    SECTION("of the smallest word by minus one") {
        cpu.set(3, 0xFFFFFFFF80000000);
        cpu.set(4, 0xFFFFFFFFFFFFFFFF);
        cpu.run({r_type(0x1A, 3, 4, 0)});
        CHECK(cpu.state.lo.dwords[0] == 0xFFFFFFFF80000000);
        CHECK(cpu.state.hi.dwords[0] == 0);
    }
    SECTION("unsigned by zero") {
        cpu.set(3, 5);
        cpu.run({r_type(0x1B, 3, 0, 0)});
        CHECK(cpu.state.lo.dwords[0] == 0xFFFFFFFFFFFFFFFF);
        CHECK(cpu.state.hi.dwords[0] == 5);
    }
}

TEST_CASE("a taken branch runs its delay slot first") {
    Cpu cpu;

    cpu.run({
        i_type(0x04, 0, 0, 2), // BEQ, past one word after the delay slot
        addiu(3, 0, 1),
        addiu(4, 0, 1), // Skipped
        addiu(5, 0, 1),
    });

    CHECK(cpu.reg(3) == 1);
    CHECK(cpu.reg(4) == 0);
    CHECK(cpu.reg(5) == 1);
}

TEST_CASE("branch-likely skips its delay slot when not taken") {
    Cpu cpu;

    cpu.run({
        i_type(0x15, 0, 0, 2), // BNEL, not taken
        addiu(3, 0, 1),        // Nullified
        addiu(4, 0, 1),
    });

    CHECK(cpu.reg(3) == 0);
    CHECK(cpu.reg(4) == 1);
}

TEST_CASE("branch-likely runs its delay slot when taken") {
    Cpu cpu;

    cpu.run({i_type(0x14, 0, 0, 2), addiu(3, 0, 1)});

    CHECK(cpu.reg(3) == 1);
    CHECK(cpu.state.pc == code_base + 12);
}

TEST_CASE("jal links past its delay slot") {
    Cpu cpu;

    cpu.run({(0x03u << 26) | ((code_base + 0x100) >> 2), nop});

    CHECK(cpu.reg(31) == code_base + 8);
    CHECK(cpu.state.pc == code_base + 0x100);
}

TEST_CASE("jalr links to rd") {
    Cpu cpu;
    cpu.set(3, code_base + 0x100);

    cpu.run({r_type(0x09, 3, 0, 4), nop});

    CHECK(cpu.reg(4) == code_base + 8);
    CHECK(cpu.state.pc == code_base + 0x100);
}

TEST_CASE("bgezal links whether or not it branches") {
    Cpu cpu;
    cpu.set(3, 0xFFFFFFFFFFFFFFFF);

    cpu.run({regimm(0x11, 3, 8), nop});

    CHECK(cpu.reg(31) == code_base + 8);
    CHECK(cpu.state.pc == code_base + 8);
}

TEST_CASE("a pending branch survives a run boundary") {
    Cpu cpu;

    cpu.run({i_type(0x04, 0, 0, 7)});
    CHECK(cpu.state.pc == code_base + 4);

    cpu.interpreter.run(cpu.state, 1);

    CHECK(cpu.state.pc == code_base + 0x20);
}

TEST_CASE("loads extend according to their width and sign") {
    Cpu cpu;
    cpu.bus.write<u64>(data_base, 0x8877665544332211);
    cpu.bus.write<u32>(data_base + 8, 0x89ABCDEF);

    cpu.run({
        i_type(0x20, data_reg, 3, 8), // LB
        i_type(0x24, data_reg, 4, 8), // LBU
        i_type(0x21, data_reg, 5, 8), // LH
        i_type(0x25, data_reg, 6, 8), // LHU
        i_type(0x23, data_reg, 7, 8), // LW
        i_type(0x27, data_reg, 8, 8), // LWU
        i_type(0x37, data_reg, 9, 0), // LD
    });

    CHECK(cpu.reg(3) == 0xFFFFFFFFFFFFFFEF);
    CHECK(cpu.reg(4) == 0xEF);
    CHECK(cpu.reg(5) == 0xFFFFFFFFFFFFCDEF);
    CHECK(cpu.reg(6) == 0xCDEF);
    CHECK(cpu.reg(7) == 0xFFFFFFFF89ABCDEF);
    CHECK(cpu.reg(8) == 0x89ABCDEF);
    CHECK(cpu.reg(9) == 0x8877665544332211);
}

TEST_CASE("stores write only their width") {
    Cpu cpu;
    cpu.bus.write<u64>(data_base, 0xFFFFFFFFFFFFFFFF);
    cpu.set(3, 0x1122334455667788);

    cpu.run({i_type(0x28, data_reg, 3, 0), i_type(0x29, data_reg, 3, 2)});

    CHECK(cpu.bus.read<u64>(data_base) == 0xFFFFFFFF7788FF88);
}

TEST_CASE("lwl and lwr together read an unaligned word") {
    for (u32 offset = 0; offset < 4; ++offset) {
        Cpu cpu;
        cpu.bus.write<u64>(data_base, 0x8877665544332211);

        cpu.run({i_type(0x22, data_reg, 3, offset + 3), i_type(0x26, data_reg, 3, offset)});

        const auto expected = static_cast<u32>(0x8877665544332211 >> (offset * 8));
        CHECK(static_cast<u32>(cpu.reg(3)) == expected);
    }
}

TEST_CASE("ldl and ldr together read an unaligned doubleword") {
    for (u32 offset = 0; offset < 8; ++offset) {
        Cpu cpu;
        cpu.bus.write<u64>(data_base, 0x8877665544332211);
        cpu.bus.write<u64>(data_base + 8, 0xFFEEDDCCBBAA9900);

        cpu.run({i_type(0x1A, data_reg, 3, offset + 7), i_type(0x1B, data_reg, 3, offset)});

        const u64 expected = offset == 0 ? 0x8877665544332211
                                         : (0x8877665544332211 >> (offset * 8)) |
                                               (0xFFEEDDCCBBAA9900 << (64 - offset * 8));
        CHECK(cpu.reg(3) == expected);
    }
}

TEST_CASE("swl and swr together write an unaligned word") {
    for (u32 offset = 0; offset < 4; ++offset) {
        Cpu cpu;
        cpu.set(3, 0x11223344);

        cpu.run({i_type(0x2A, data_reg, 3, offset + 3), i_type(0x2E, data_reg, 3, offset)});

        CHECK(cpu.bus.read<u64>(data_base) == u64{0x11223344} << (offset * 8));
    }
}

TEST_CASE("sdl and sdr together write an unaligned doubleword") {
    for (u32 offset = 0; offset < 8; ++offset) {
        Cpu cpu;
        cpu.set(3, 0x1122334455667788);

        cpu.run({i_type(0x2C, data_reg, 3, offset + 7), i_type(0x2D, data_reg, 3, offset)});

        CHECK(cpu.bus.read<u64>(data_base) == 0x1122334455667788ull << (offset * 8));
    }
}

TEST_CASE("lq and sq ignore the low address bits") {
    Cpu cpu;
    cpu.bus.write<u64>(data_base, 0x1111);
    cpu.bus.write<u64>(data_base + 8, 0x2222);

    cpu.run({
        i_type(0x1E, data_reg, 3, 7),    // LQ from data_base + 7
        i_type(0x1F, data_reg, 3, 0x2F), // SQ to data_base + 0x2F
    });

    CHECK(cpu.state.gpr[3].dwords[0] == 0x1111);
    CHECK(cpu.state.gpr[3].dwords[1] == 0x2222);
    CHECK(cpu.bus.read<u64>(data_base + 0x20) == 0x1111);
    CHECK(cpu.bus.read<u64>(data_base + 0x28) == 0x2222);
}

TEST_CASE("pcpyld packs two low doublewords") {
    Cpu cpu;
    cpu.set(3, 0xAAAA);
    cpu.set(4, 0xBBBB);

    cpu.run({(0x1Cu << 26) | r_type(0x09, 3, 4, 5, 0x0E)});

    CHECK(cpu.state.gpr[5].dwords[0] == 0xBBBB);
    CHECK(cpu.state.gpr[5].dwords[1] == 0xAAAA);
}

TEST_CASE("mtsab and mtsah follow the manual's formula") {
    Cpu cpu;
    cpu.set(3, 3);

    cpu.run({regimm(0x18, 3, 5)});
    CHECK(cpu.state.sa == 6 * 8);

    cpu.state.jump_to(code_base);
    cpu.run({regimm(0x19, 3, 5)});
    CHECK(cpu.state.sa == 6 * 16);
}

TEST_CASE("kseg0 and kseg1 reach physical memory") {
    Cpu cpu;
    cpu.bus.write<u32>(data_base, 0xAA);
    cpu.set(data_reg, 0xFFFFFFFF80000000 | data_base);
    cpu.set(3, 0xFFFFFFFFA0000000 | data_base);

    cpu.run({i_type(0x23, data_reg, 4, 0), i_type(0x23, 3, 5, 0)});

    CHECK(cpu.reg(4) == 0xAA);
    CHECK(cpu.reg(5) == 0xAA);
}

TEST_CASE("the smoke program stores its value and spins") {
    Cpu cpu;

    // The same instructions as tests/ee/smoke.S.
    cpu.run({0x3C0C1234, 0x358C5678, 0x718C6B89, 0x3C0E0020, 0xADCC0000, spin, nop});
    cpu.interpreter.run(cpu.state, 100);

    CHECK(cpu.bus.read<u32>(data_base) == 0x12345678);
    CHECK(cpu.state.gpr[13].dwords[1] == 0x12345678);
    CHECK(cpu.state.pc >= code_base + 0x14);
    CHECK(cpu.state.pc <= code_base + 0x18);
}

TEST_CASE("behaviour without an implementation stops with a clear message") {
    using Catch::Matchers::ContainsSubstring;

    Cpu cpu;
    cpu.state.cop0[cop0::status] |= cop0::status_cu2;

    SECTION("valid instructions the emulator lacks") {
        CHECK_THROWS_WITH(cpu.run({0x4A000000}),
                          ContainsSubstring("no vector units") && ContainsSubstring("0x00100000"));
    }
}

TEST_CASE("a backward branch over NOPs spends the slice at once") {
    Cpu cpu;
    const u32 start = cpu.state.pc;

    cpu.bus.write<u32>(start, 0);
    cpu.bus.write<u32>(start + 4, 0);
    cpu.bus.write<u32>(start + 8, 0x1000FFFD); // b start
    cpu.bus.write<u32>(start + 12, 0);

    CHECK(cpu.interpreter.run(cpu.state, 1'000'000) == 1'000'000);
    CHECK(cpu.state.pc == start + 12);
}

TEST_CASE("a backward branch over real work isn't skipped") {
    Cpu cpu;
    const u32 start = cpu.state.pc;

    cpu.bus.write<u32>(start, 0x24630001);     // addiu $3, $3, 1
    cpu.bus.write<u32>(start + 4, 0x1000FFFE); // b start
    cpu.bus.write<u32>(start + 8, 0);

    cpu.interpreter.run(cpu.state, 30);

    CHECK(cpu.state.gpr[3].dwords[0] == 10);
}

TEST_CASE("a breakpoint fires once, and can redirect execution") {
    Cpu cpu;
    int fired = 0;
    cpu.interpreter.set_breakpoint(code_base + 4, [&](EeState& state) {
        ++fired;
        state.jump_to(code_base + 12);
    });

    cpu.bus.write<u32>(code_base + 12, 0x24030007); // addiu $3, $0, 7
    cpu.interpreter.run(cpu.state, 3);

    CHECK(fired == 1);
    CHECK(cpu.reg(3) == 7);
}
