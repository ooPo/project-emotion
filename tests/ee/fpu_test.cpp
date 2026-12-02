#include "bus/bus.h"
#include "ee/ee_fpu.h"
#include "ee/ee_interpreter.h"

#include <catch2/catch_test_macros.hpp>
#include <initializer_list>

namespace {

constexpr u32 one = 0x3F800000;
constexpr u32 two = 0x40000000;
constexpr u32 three = 0x40400000;
constexpr u32 four = 0x40800000;
constexpr u32 six = 0x40C00000;
constexpr u32 huge = 0x7F000000;
constexpr u32 fmax = 0x7FFFFFFF;

constexpr u32 fd = 3;
constexpr u32 fs = 1;
constexpr u32 ft = 2;

constexpr u32 s_format(u32 funct) {
    return (0x11u << 26) | (0x10u << 21) | (ft << 16) | (fs << 11) | (fd << 6) | funct;
}

// Runs one arithmetic operation on FPRs 1 and 2, with the result in FPR 3.
void run(EeState& state, EeOp op, u32 a, u32 b) {
    state.fpr[fs] = a;
    state.fpr[ft] = b;
    execute_ee_fpu(state, op, {(ft << 16) | (fs << 11) | (fd << 6)});
}

bool has(const EeState& state, u32 flags) {
    return (state.fcr31 & flags) == flags;
}

} // namespace

TEST_CASE("FCR31 starts with its fixed bits") {
    const EeState state;

    CHECK(state.fcr31 == 0x01000001);
}

TEST_CASE("arithmetic stores its result in fd") {
    EeState state;

    run(state, EeOp::AddS, one, two);
    CHECK(state.fpr[fd] == three);

    run(state, EeOp::SubS, three, two);
    CHECK(state.fpr[fd] == one);

    run(state, EeOp::MulS, two, three);
    CHECK(state.fpr[fd] == six);

    run(state, EeOp::DivS, six, two);
    CHECK(state.fpr[fd] == three);

    run(state, EeOp::SqrtS, 0, four);
    CHECK(state.fpr[fd] == two);

    run(state, EeOp::RsqrtS, one, four);
    CHECK(state.fpr[fd] == 0x3F000000);
}

TEST_CASE("accumulator forms store in ACC") {
    EeState state;
    state.fpr[fd] = 0xABCD;

    run(state, EeOp::AddaS, one, two);
    CHECK(state.acc == three);

    run(state, EeOp::SubaS, three, two);
    CHECK(state.acc == one);

    run(state, EeOp::MulaS, two, three);
    CHECK(state.acc == six);

    CHECK(state.fpr[fd] == 0xABCD);
}

TEST_CASE("overflow sets its cause and sticky flags") {
    EeState state;

    run(state, EeOp::MulS, huge, huge);

    CHECK(state.fpr[fd] == fmax);
    CHECK(has(state, fcr31::overflow | fcr31::sticky_overflow));
}

TEST_CASE("cause flags clear on the next operation, and sticky flags stay") {
    EeState state;
    run(state, EeOp::MulS, huge, huge);

    run(state, EeOp::AddS, one, two);

    CHECK_FALSE(has(state, fcr31::overflow));
    CHECK(has(state, fcr31::sticky_overflow));
}

TEST_CASE("underflow sets its flags") {
    EeState state;

    run(state, EeOp::MulS, 0x00800000, 0x00800000);

    CHECK(state.fpr[fd] == 0);
    CHECK(has(state, fcr31::underflow | fcr31::sticky_underflow));
}

TEST_CASE("division sets I and D as the manual says") {
    EeState state;

    run(state, EeOp::DivS, 0, 0);
    CHECK(has(state, fcr31::invalid | fcr31::sticky_invalid));

    run(state, EeOp::DivS, one, 0);
    CHECK_FALSE(has(state, fcr31::invalid));
    CHECK(has(state, fcr31::sticky_invalid));
    CHECK(has(state, fcr31::divide_by_zero | fcr31::sticky_divide_by_zero));
}

TEST_CASE("division overflow clamps without setting O") {
    EeState state;

    run(state, EeOp::DivS, huge, 0x00800000);

    CHECK(state.fpr[fd] == fmax);
    CHECK_FALSE(has(state, fcr31::overflow));
}

TEST_CASE("a negative square root uses its absolute value and sets I") {
    EeState state;

    run(state, EeOp::SqrtS, 0, 0xC0800000);

    CHECK(state.fpr[fd] == two);
    CHECK(has(state, fcr31::invalid | fcr31::sticky_invalid));
}

TEST_CASE("sign operations clear O and U") {
    EeState state;
    run(state, EeOp::MulS, huge, huge);

    run(state, EeOp::NegS, one, 0);
    CHECK(state.fpr[fd] == 0xBF800000);
    CHECK_FALSE(has(state, fcr31::overflow));

    run(state, EeOp::MulS, huge, huge);
    run(state, EeOp::AbsS, 0xBF800000, 0);
    CHECK(state.fpr[fd] == one);
    CHECK_FALSE(has(state, fcr31::overflow));
}

TEST_CASE("mov leaves the flags alone") {
    EeState state;
    run(state, EeOp::MulS, huge, huge);

    run(state, EeOp::MovS, one, 0);

    CHECK(state.fpr[fd] == one);
    CHECK(has(state, fcr31::overflow));
}

TEST_CASE("max and min follow the manual's zero table") {
    constexpr u32 minus_zero = 0x80000000;
    EeState state;

    run(state, EeOp::MaxS, 0, minus_zero);
    CHECK(state.fpr[fd] == 0);
    run(state, EeOp::MaxS, minus_zero, 0);
    CHECK(state.fpr[fd] == 0);
    run(state, EeOp::MinS, 0, minus_zero);
    CHECK(state.fpr[fd] == minus_zero);
    run(state, EeOp::MinS, minus_zero, 0);
    CHECK(state.fpr[fd] == minus_zero);

    run(state, EeOp::MaxS, one, two);
    CHECK(state.fpr[fd] == two);
    run(state, EeOp::MinS, one, two);
    CHECK(state.fpr[fd] == one);
}

TEST_CASE("compares set only C") {
    EeState state;

    run(state, EeOp::CEqS, one, one);
    CHECK(has(state, fcr31::condition));
    run(state, EeOp::CEqS, one, two);
    CHECK_FALSE(has(state, fcr31::condition));

    run(state, EeOp::CLtS, one, two);
    CHECK(has(state, fcr31::condition));
    run(state, EeOp::CLtS, one, one);
    CHECK_FALSE(has(state, fcr31::condition));

    run(state, EeOp::CLeS, one, one);
    CHECK(has(state, fcr31::condition));
    run(state, EeOp::CLeS, two, one);
    CHECK_FALSE(has(state, fcr31::condition));

    run(state, EeOp::CEqS, 0, 0x80000000);
    CHECK(has(state, fcr31::condition));

    run(state, EeOp::CFS, one, one);
    CHECK_FALSE(has(state, fcr31::condition));
}

TEST_CASE("conversions reinterpret FPR contents") {
    EeState state;

    run(state, EeOp::CvtSW, 3, 0);
    CHECK(state.fpr[fd] == three);

    run(state, EeOp::CvtWS, three, 0);
    CHECK(state.fpr[fd] == 3);
}

TEST_CASE("madd adds a product to ACC") {
    EeState state;
    state.acc = one;

    run(state, EeOp::MaddS, two, three);
    CHECK(state.fpr[fd] == 0x40E00000); // 7

    run(state, EeOp::MaddaS, two, three);
    CHECK(state.acc == 0x40E00000);
}

TEST_CASE("msub subtracts a product from ACC") {
    EeState state;
    state.acc = six;

    run(state, EeOp::MsubS, two, one);
    CHECK(state.fpr[fd] == four);

    run(state, EeOp::MsubaS, two, one);
    CHECK(state.acc == four);
}

// These three are what our console does, where the manual's pseudo-code says otherwise.
TEST_CASE("madd takes an ACC at exponent 0xFF as an ordinary number") {
    EeState state;
    state.acc = 0x7F800000;

    run(state, EeOp::MaddS, one, one);

    CHECK(state.fpr[fd] == 0x7F800000);
    CHECK_FALSE(has(state, fcr31::overflow));
    CHECK_FALSE(has(state, fcr31::sticky_overflow));
}

TEST_CASE("msub gives an overflowing product the other sign, whatever ACC holds") {
    EeState state;
    state.acc = 0x7F000000;

    run(state, EeOp::MsubS, 0x3FFFFFFF, 0x7F800001);

    CHECK(state.fpr[fd] == 0xFFFFFFFF);
    CHECK(has(state, fcr31::overflow | fcr31::sticky_overflow));
}

TEST_CASE("madd adds a zero product as any zero: -0 and +0 make +0") {
    EeState state;
    state.acc = 0x80000000;

    run(state, EeOp::MaddS, 0, 0);

    CHECK(state.fpr[fd] == 0);
}

TEST_CASE("an overflowing product wins, with its own sign") {
    EeState state;
    state.acc = one;

    run(state, EeOp::MaddS, huge, 0xFF000000);

    CHECK(state.fpr[fd] == 0xFFFFFFFF);
    CHECK(has(state, fcr31::overflow | fcr31::sticky_overflow));
}

TEST_CASE("a product underflow leaves ACC and sets only the sticky flag") {
    EeState state;
    state.acc = one;

    run(state, EeOp::MaddS, 0x00800000, 0x00800000);

    CHECK(state.fpr[fd] == one);
    CHECK(has(state, fcr31::sticky_underflow));
    CHECK_FALSE(has(state, fcr31::underflow));
}

TEST_CASE("FCR31 keeps its fixed bits when written") {
    EeState state;
    state.gpr[4].words[0] = 0xFFFFFFFF;

    execute_ee_fpu(state, EeOp::Ctc1, {(4u << 16) | (31u << 11)});

    CHECK(state.fcr31 == (0x01000001 | 0x0083C078));
}

TEST_CASE("control register numbers 16 to 31 read FCR31, and only 31 writes it") {
    // tests/hardware/fcr_probe.c
    EeState state;
    state.gpr[4].words[0] = 0xFFFFFFFF;
    for (u32 reg = 0; reg < 31; ++reg) {
        execute_ee_fpu(state, EeOp::Ctc1, {(4u << 16) | (reg << 11)});
    }
    CHECK(state.fcr31 == 0x01000001);

    execute_ee_fpu(state, EeOp::Ctc1, {(4u << 16) | (31u << 11)});
    for (u32 reg = 0; reg < 32; ++reg) {
        execute_ee_fpu(state, EeOp::Cfc1, {(5u << 16) | (reg << 11)});
        CHECK(state.gpr[5].words[0] == (reg < 16 ? 0x00002E20u : 0x0183C079u));
    }
}

TEST_CASE("moves sign-extend into GPRs") {
    EeState state;
    state.fpr[fs] = 0x80000000;

    execute_ee_fpu(state, EeOp::Mfc1, {(4u << 16) | (fs << 11)});

    CHECK(state.gpr[4].dwords[0] == 0xFFFFFFFF80000000);

    state.gpr[5].dwords[0] = 0x1234;
    execute_ee_fpu(state, EeOp::Mtc1, {(5u << 16) | (fs << 11)});

    CHECK(state.fpr[fs] == 0x1234);
}

namespace {

constexpr u32 kernel_code = 0xA0100000;

class Cpu {
public:
    Cpu() {
        bus.map_memory(0, ram, Bus::Access::ReadWrite);
        state.cop0[cop0::status] = cop0::status_cu1;
        state.jump_to(kernel_code);
    }

    void run(std::initializer_list<u32> code) {
        u32 address = kernel_code & 0x1FFFFFFF;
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
    EeState state;
    EeInterpreter interpreter{bus};
};

} // namespace

TEST_CASE("the interpreter routes COP1 instructions") {
    Cpu cpu;
    cpu.state.fpr[fs] = one;
    cpu.state.fpr[ft] = two;

    cpu.run({s_format(0)});

    CHECK(cpu.state.fpr[fd] == three);
}

TEST_CASE("lwc1 and swc1 move words through memory") {
    Cpu cpu;
    cpu.state.gpr[4].dwords[0] = 0xFFFFFFFFA0200000;
    cpu.bus.write<u32>(0x00200000, one);

    cpu.run({
        (0x31u << 26) | (4u << 21) | (5u << 16),      // LWC1 $f5, 0($4)
        (0x39u << 26) | (4u << 21) | (5u << 16) | 16, // SWC1 $f5, 16($4)
    });

    CHECK(cpu.state.fpr[5] == one);
    CHECK(cpu.bus.read<u32>(0x00200010) == one);
}

TEST_CASE("bc1 branches on C") {
    Cpu cpu;

    SECTION("bc1t with C set") {
        cpu.state.fcr31 |= fcr31::condition;
        cpu.run({(0x11u << 26) | (8u << 21) | (1u << 16) | 3, 0});
        CHECK(cpu.state.pc == kernel_code + 0x10);
    }
    SECTION("bc1f with C clear") {
        cpu.run({(0x11u << 26) | (8u << 21) | 3, 0});
        CHECK(cpu.state.pc == kernel_code + 0x10);
    }
    SECTION("bc1tl skips its delay slot when not taken") {
        cpu.run({(0x11u << 26) | (8u << 21) | (3u << 16) | 3});
        CHECK(cpu.state.pc == kernel_code + 8);
    }
}

TEST_CASE("COP1 needs CU1, whatever the mode") {
    Cpu cpu;
    cpu.state.cop0[cop0::status] = 0;

    SECTION("arithmetic") {
        cpu.run({s_format(0)});
    }
    SECTION("lwc1") {
        cpu.run({0x31u << 26});
    }
    SECTION("bc1") {
        cpu.run({(0x11u << 26) | (8u << 21) | 3});
    }

    CHECK(((cpu.state.cop0[cop0::cause] >> 2) & 31) == 11);
    CHECK(((cpu.state.cop0[cop0::cause] >> 28) & 3) == 1);
}
