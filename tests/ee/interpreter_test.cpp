#include "bus/bus.h"
#include "ee/ee_interpreter.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <initializer_list>
#include <memory>
#include <vector>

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
        // An instruction at a time, each with its wait, as an uncached load's.
        for (std::size_t i = 0; i < code.size(); ++i) {
            interpreter.run(state, 1);
            if (state.stall != 0) {
                interpreter.run(state, state.stall);
            }
        }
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

TEST_CASE("mtsab and mtsah keep a count of bytes, as MFSA reads it back") {
    Cpu cpu;
    cpu.set(3, 3);

    cpu.run({regimm(0x18, 3, 5)});
    CHECK(cpu.state.sa == 6);

    cpu.state.jump_to(code_base);
    cpu.run({regimm(0x19, 3, 5)});
    CHECK(cpu.state.sa == 6 * 2);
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

namespace {

// A status register that only changes when the test says so, as INTC_STAT does between events.
class StatusRegister : public IoDevice {
public:
    u32 value = 0;

    u128 read(u32, unsigned) override {
        u128 result{};
        result.words[0] = value;
        return result;
    }
    void write(u32, unsigned, u128) override {}
};

} // namespace

TEST_CASE("a poll loop skipped again without its pass ends as if the pass had run") {
    constexpr u32 intc_stat = 0x1000F000;

    // Waits for bit 2 of INTC_STAT, then counts in $4.
    const std::vector<u32> program = {
        0x3C031001, // lui $3, 0x1001
        0x8C62F000, // loop: lw $2, -0x1000($3), which is INTC_STAT
        0x30420004, // andi $2, $2, 4
        0x1040FFFD, // beq $2, $0, loop
        0x00000000, // nop
        0x24840001, // done: addiu $4, $4, 1
        0x1000FFFE, // b done
        0x00000000, // nop
    };

    // One interpreter, which remembers the loop between slices, and one made afresh for each
    // slice from what the last one saved, as resuming a state would, which runs a pass each
    // time, since a saved state leaves out what's only there to go faster.
    Cpu kept;
    Cpu fresh;
    StatusRegister kept_status;
    StatusRegister fresh_status;
    kept.bus.map_device(intc_stat, Bus::page_size, kept_status);
    fresh.bus.map_device(intc_stat, Bus::page_size, fresh_status);
    for (Cpu* cpu : {&kept, &fresh}) {
        for (std::size_t i = 0; i < program.size(); ++i) {
            cpu->bus.write<u32>(code_base + static_cast<u32>(i * 4), program[i]);
        }
    }

    std::vector<u8> saved;
    const auto run_both = [&](u64 cycles) {
        const u64 kept_spent = kept.interpreter.run(kept.state, cycles);
        EeInterpreter once{fresh.bus};
        if (!saved.empty()) {
            StateArchive loading = StateArchive::for_loading(saved);
            once.serialize(loading);
        }
        const u64 fresh_spent = once.run(fresh.state, cycles);
        StateArchive saving = StateArchive::for_saving();
        once.serialize(saving);
        saved = saving.take_bytes();
        CHECK(kept_spent == fresh_spent);
        CHECK(kept.state.pc == fresh.state.pc);
        CHECK(kept.state.in_delay_slot == fresh.state.in_delay_slot);
        CHECK(kept.state.cop0 == fresh.state.cop0);
        for (u32 reg = 0; reg < 32; ++reg) {
            INFO("register " << reg);
            CHECK(kept.state.gpr[reg].dwords[0] == fresh.state.gpr[reg].dwords[0]);
        }
    };

    for (u64 cycles : {50, 3, 64, 64, 2, 64, 100}) {
        run_both(cycles);
    }
    kept_status.value = 4;
    fresh_status.value = 4;
    for (u64 cycles : {64, 64}) {
        run_both(cycles);
    }
    CHECK(kept.state.gpr[4].dwords[0] > 0);
}

// What the EE waits, as scripts/ee-timing measured it on the console
// (docs/hardware/ee-hardware.md).
namespace {

constexpr u32 load_word(u32 rt, u32 base, u32 offset = 0) {
    return i_type(0x23, base, rt, offset);
}

// The cycles a program takes, run an instruction at a time.
u64 cycles_for(Cpu& cpu, std::initializer_list<u32> code) {
    const u64 before = cpu.state.cycles;
    cpu.state.jump_to(code_base);
    cpu.run(code);
    return cpu.state.cycles - before;
}

} // namespace

TEST_CASE("a load waits by where it reads") {
    Cpu cpu; // From reset, with ERL set: kuseg and kseg1 are uncached, kseg0 cached
    StatusRegister intc;
    StatusRegister gs;
    cpu.bus.map_device(0x1000F000, Bus::page_size, intc);
    cpu.bus.map_device(0x12001000, Bus::page_size, gs);

    cpu.set(3, 0x80000000 | data_base);
    CHECK(cycles_for(cpu, {load_word(4, 3)}) == 1); // Cached: the caches aren't modelled
    cpu.set(3, 0xA0000000 | data_base);
    CHECK(cycles_for(cpu, {load_word(4, 3)}) == 30); // Uncached main memory
    cpu.set(3, 0xB000F000);
    CHECK(cycles_for(cpu, {load_word(4, 3)}) == 10); // INTC's I_STAT
    cpu.set(3, 0xB2001000);
    CHECK(cycles_for(cpu, {load_word(4, 3)}) == 84); // The GS's CSR
}

TEST_CASE("a store to uncached memory waits for the bus") {
    Cpu cpu;
    const u32 store = i_type(0x2B, 3, 4, 0); // SW
    cpu.set(3, 0x80000000 | data_base);
    CHECK(cycles_for(cpu, {store, store}) == 2); // Cached
    cpu.set(3, 0xA0000000 | data_base);
    // The first goes at once; the second waits for the bus, six cycles from the first.
    CHECK(cycles_for(cpu, {store, store}) == 7);
}

TEST_CASE("MFLO waits for a DIV's or MULT's result") {
    Cpu cpu;
    cpu.set(5, 100);
    cpu.set(6, 7);
    const u32 div = r_type(0x1A, 5, 6, 0);
    const u32 mult = r_type(0x18, 5, 6, 0);
    const u32 mflo = r_type(0x12, 0, 0, 4);

    CHECK(cycles_for(cpu, {div, mflo}) == 38);
    CHECK(cpu.reg(4) == 14);
    CHECK(cycles_for(cpu, {mult, mflo}) == 4); // MFLO three cycles after MULT, as ee_timing.h
    CHECK(cpu.reg(4) == 700);
    // Work in between hides the wait.
    CHECK(cycles_for(cpu, {mult, nop, nop, nop, mflo}) == 5);
}

TEST_CASE("A MULT waits for its pipe, not for the last MULT's result") {
    Cpu cpu;
    Cpu other;
    const u32 mult = r_type(0x18, 5, 6, 0);
    const u32 mult1 = (0x1Cu << 26) | (5u << 21) | (6u << 16) | 0x18; // MMI MULT1
    // The second MULT waits a cycle for MULT's pipe, busy two cycles after each.
    CHECK(cycles_for(cpu, {mult, mult}) == 3);
    // MULT1 has a pipe of its own.
    CHECK(cycles_for(other, {mult, mult1}) == 2);
}
