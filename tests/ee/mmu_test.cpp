#include "bus/bus.h"
#include "ee/ee_exceptions.h"
#include "ee/ee_interpreter.h"
#include "ee/ee_mmu.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>
#include <initializer_list>

namespace {

constexpr u32 global = 1;
constexpr u32 valid = 2;
constexpr u32 dirty = 4;
constexpr u32 uncached = 2u << 3;
constexpr u32 scratchpad = 1u << 31;

constexpr u32 kernel_code = 0xA0100000; // kseg1, so that fetches never touch the TLB
constexpr u32 data_base = 0x00200000;

constexpr u32 tlbr = 0x42000001;
constexpr u32 tlbwi = 0x42000002;
constexpr u32 tlbwr = 0x42000006;
constexpr u32 tlbp = 0x42000008;

constexpr u32 entry_lo(u32 physical, u32 flags) {
    return ((physical >> 12) << 6) | uncached | flags;
}

constexpr u32 i_type(u32 opcode, u32 rs, u32 rt, u32 immediate) {
    return (opcode << 26) | (rs << 21) | (rt << 16) | (immediate & 0xFFFF);
}

constexpr u32 load_word(u32 rt, u32 base) {
    return i_type(0x23, base, rt, 0);
}

constexpr u32 store_word(u32 rt, u32 base) {
    return i_type(0x2B, base, rt, 0);
}

constexpr u32 exc_code(const EeState& state) {
    return (state.cop0[cop0::cause] >> 2) & 31;
}

class Cpu {
public:
    Cpu() {
        bus.map_memory(0, ram, Bus::Access::ReadWrite);
        state.cop0[cop0::status] = 0;
        state.jump_to(kernel_code);
    }

    void map(u32 index, u32 hi, u32 lo0, u32 lo1, u32 mask = 0) {
        state.cop0[cop0::entry_hi] = hi;
        state.cop0[cop0::entry_lo0] = lo0;
        state.cop0[cop0::entry_lo1] = lo1;
        state.cop0[cop0::page_mask] = mask;
        write_ee_tlb(state, index);
        state.cop0[cop0::entry_hi] = 0;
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

    u64 reg(u32 index) const { return state.gpr[index].dwords[0]; }
    void set(u32 index, u64 value) { state.gpr[index].dwords[0] = value; }
    u32& cop(u32 index) { return state.cop0[index]; }

    EeTranslation translate(u32 address, EeAccess access = EeAccess::Load) {
        u32 hint = 0;
        return *translate_ee(state, address, access, hint);
    }

    EeMmuFault fault(u32 address, EeAccess access = EeAccess::Load) {
        u32 hint = 0;
        return translate_ee(state, address, access, hint).error();
    }

    bool translates(u32 address, EeAccess access = EeAccess::Load) {
        u32 hint = 0;
        return translate_ee(state, address, access, hint).has_value();
    }

    Memory ram{4 * 1024 * 1024};
    Bus bus;
    EeState state;
    EeInterpreter interpreter{bus};
};

} // namespace

TEST_CASE("unmapped segments ignore the TLB") {
    Cpu cpu;

    CHECK(cpu.translate(0x80001000).address == 0x00001000);
    CHECK(cpu.translate(0x9FC00000).address == 0x1FC00000);
    CHECK(cpu.translate(0xA0001000).address == 0x00001000);
    CHECK(cpu.translate(0xBFC00000).address == 0x1FC00000);
}

TEST_CASE("ERL unmaps all of kuseg") {
    Cpu cpu;
    cpu.cop(cop0::status) = cop0::status_erl;

    CHECK(cpu.translate(0x00100000).address == 0x00100000);
    CHECK(cpu.translate(0x7FFFFFFC).address == 0x7FFFFFFC);
}

TEST_CASE("even and odd pages use their own EntryLo") {
    Cpu cpu;
    cpu.map(0, 0x00100000, entry_lo(0x00300000, valid | dirty | global),
            entry_lo(0x00500000, valid | dirty | global));

    CHECK(cpu.translate(0x00100123).address == 0x00300123);
    CHECK(cpu.translate(0x00101123).address == 0x00500123);
}

TEST_CASE("large pages select by their own size") {
    Cpu cpu;
    constexpr u32 mask_16k = 0x00006000;
    cpu.map(0, 0x01000000, entry_lo(0x00300000, valid | global),
            entry_lo(0x00700000, valid | global), mask_16k);

    CHECK(cpu.translate(0x01003FFC).address == 0x00303FFC);
    CHECK(cpu.translate(0x01004004).address == 0x00700004);
}

TEST_CASE("16 MB pages work") {
    Cpu cpu;
    constexpr u32 mask_16m = 0x01FFE000;
    cpu.map(0, 0x20000000, entry_lo(0, valid | global), entry_lo(0x01000000, valid | global),
            mask_16m);

    CHECK(cpu.translate(0x20ABCDE0).address == 0x00ABCDE0);
    CHECK(cpu.translate(0x21ABCDE0).address == 0x01ABCDE0);
}

TEST_CASE("the ASID separates processes unless the entry is global") {
    Cpu cpu;
    cpu.map(0, 0x00100000 | 5, entry_lo(0x00300000, valid), entry_lo(0x00300000, valid));

    cpu.cop(cop0::entry_hi) = 5;
    CHECK(cpu.translates(0x00100000));

    cpu.cop(cop0::entry_hi) = 6;
    CHECK(cpu.fault(0x00100000) == EeMmuFault::TlbRefill);
}

TEST_CASE("G needs both EntryLo registers") {
    Cpu cpu;
    cpu.map(0, 0x00100000 | 5, entry_lo(0x00300000, valid | global), entry_lo(0x00300000, valid));

    cpu.cop(cop0::entry_hi) = 6;

    CHECK(cpu.fault(0x00100000) == EeMmuFault::TlbRefill);
}

TEST_CASE("translation faults follow the flow chart") {
    Cpu cpu;
    cpu.map(0, 0x00100000, entry_lo(0x00300000, global), entry_lo(0x00300000, valid | global));

    CHECK(cpu.fault(0x00200000) == EeMmuFault::TlbRefill);
    CHECK(cpu.fault(0x00100000) == EeMmuFault::TlbInvalid);
    CHECK(cpu.fault(0x00101000, EeAccess::Store) == EeMmuFault::TlbModified);
    CHECK(cpu.translates(0x00101000, EeAccess::Load));
}

TEST_CASE("a stale hint can't produce a wrong translation") {
    Cpu cpu;
    cpu.map(3, 0x00100000, entry_lo(0x00300000, valid | global),
            entry_lo(0x00300000, valid | global));
    cpu.map(7, 0x00200000, entry_lo(0x00500000, valid | global),
            entry_lo(0x00500000, valid | global));

    u32 hint = 3;
    CHECK(translate_ee(cpu.state, 0x00100000, EeAccess::Load, hint)->address == 0x00300000);
    CHECK(hint == 3);

    CHECK(translate_ee(cpu.state, 0x00200000, EeAccess::Load, hint)->address == 0x00500000);
    CHECK(hint == 7);

    hint = 9999;
    CHECK(translate_ee(cpu.state, 0x00100000, EeAccess::Load, hint)->address == 0x00300000);
}

TEST_CASE("user mode can only reach useg") {
    Cpu cpu;
    cpu.cop(cop0::status) = 2u << 3;

    CHECK(cpu.fault(0x80000000) == EeMmuFault::AddressError);
    CHECK(cpu.fault(0xA0000000) == EeMmuFault::AddressError);
    CHECK(cpu.fault(0xC0000000) == EeMmuFault::AddressError);
    CHECK(cpu.fault(0xE0000000) == EeMmuFault::AddressError);
    CHECK(cpu.fault(0x00000000) == EeMmuFault::TlbInvalid);
    CHECK(cpu.fault(0x00100000) == EeMmuFault::TlbRefill);
}

TEST_CASE("supervisor mode adds sseg") {
    Cpu cpu;
    cpu.cop(cop0::status) = 1u << 3;

    CHECK(cpu.fault(0x80000000) == EeMmuFault::AddressError);
    CHECK(cpu.fault(0xA0000000) == EeMmuFault::AddressError);
    CHECK(cpu.fault(0xC0000000) == EeMmuFault::TlbRefill);
    CHECK(cpu.fault(0xE0000000) == EeMmuFault::AddressError);
}

TEST_CASE("EXL gives kernel addressing whatever KSU says") {
    Cpu cpu;
    cpu.cop(cop0::status) = (2u << 3) | cop0::status_exl;

    CHECK(cpu.translate(0x80001000).address == 0x00001000);
}

TEST_CASE("a load miss takes the refill vector") {
    Cpu cpu;
    cpu.cop(cop0::status) = cop0::status_bev;
    cpu.cop(cop0::entry_hi) = 0x42;
    cpu.cop(cop0::context) = 0x12800000;
    cpu.set(2, 0x00345678);

    cpu.run({load_word(3, 2)});

    CHECK(cpu.state.pc == 0xBFC00200);
    CHECK(exc_code(cpu.state) == 2);
    CHECK(cpu.cop(cop0::epc) == kernel_code);
    CHECK(cpu.cop(cop0::bad_vaddr) == 0x00345678);
    CHECK(cpu.cop(cop0::entry_hi) == (0x00344000 | 0x42));
    CHECK(cpu.cop(cop0::context) == (0x12800000 | (0x00344000 >> 9)));
}

TEST_CASE("the normal refill vector is the bottom of kseg0") {
    Cpu cpu;
    cpu.set(2, 0x00345678);

    cpu.run({store_word(3, 2)});

    CHECK(cpu.state.pc == 0x80000000);
    CHECK(exc_code(cpu.state) == 3);
}

TEST_CASE("a miss inside a handler uses the common vector") {
    Cpu cpu;
    cpu.cop(cop0::status) = cop0::status_exl;
    cpu.cop(cop0::epc) = 0x1234;
    cpu.set(2, 0x00345678);

    cpu.run({load_word(3, 2)});

    CHECK(cpu.state.pc == 0x80000180);
    CHECK(cpu.cop(cop0::epc) == 0x1234);
}

TEST_CASE("invalid and modified pages use the common vector") {
    Cpu cpu;
    cpu.set(2, 0x00100000);

    SECTION("invalid load") {
        cpu.map(0, 0x00100000, entry_lo(0x00300000, global), entry_lo(0x00300000, global));
        cpu.run({load_word(3, 2)});
        CHECK(cpu.state.pc == 0x80000180);
        CHECK(exc_code(cpu.state) == 2);
    }
    SECTION("invalid store") {
        cpu.map(0, 0x00100000, entry_lo(0x00300000, global), entry_lo(0x00300000, global));
        cpu.run({store_word(3, 2)});
        CHECK(exc_code(cpu.state) == 3);
    }
    SECTION("modified") {
        cpu.map(0, 0x00100000, entry_lo(0x00300000, valid | global),
                entry_lo(0x00300000, valid | global));
        cpu.run({store_word(3, 2)});
        CHECK(cpu.state.pc == 0x80000180);
        CHECK(exc_code(cpu.state) == 1);
    }
}

TEST_CASE("swl faults as a store on a read-only page") {
    Cpu cpu;
    cpu.set(2, 0x00100000);
    cpu.map(0, 0x00100000, entry_lo(0x00300000, valid | global),
            entry_lo(0x00300000, valid | global));

    cpu.run({i_type(0x2A, 2, 3, 0)});

    CHECK(exc_code(cpu.state) == 1);
}

TEST_CASE("mapped loads and stores reach the translated page") {
    Cpu cpu;
    cpu.map(0, 0x00100000, entry_lo(data_base, valid | dirty | global),
            entry_lo(data_base, valid | dirty | global));
    cpu.set(2, 0x00100010);
    cpu.set(3, 0xABCD);

    cpu.run({store_word(3, 2), load_word(4, 2)});

    CHECK(cpu.bus.read<u32>(data_base + 0x10) == 0xABCD);
    CHECK(cpu.reg(4) == 0xABCD);
}

TEST_CASE("fetches go through the TLB") {
    Cpu cpu;
    cpu.bus.write<u32>(data_base, i_type(0x09, 0, 3, 7));
    cpu.map(0, 0x00100000, entry_lo(data_base, valid | global),
            entry_lo(data_base, valid | global));
    cpu.state.jump_to(0x00100000);

    cpu.interpreter.run(cpu.state, 1);

    CHECK(cpu.reg(3) == 7);
}

TEST_CASE("a fetch miss restarts at the instruction") {
    Cpu cpu;
    cpu.state.jump_to(0x00100000);

    cpu.interpreter.run(cpu.state, 1);

    CHECK(cpu.state.pc == 0x80000000);
    CHECK(exc_code(cpu.state) == 2);
    CHECK(cpu.cop(cop0::epc) == 0x00100000);
}

TEST_CASE("the BIOS's scratchpad mapping covers 16 KB") {
    Cpu cpu;
    cpu.map(0, 0x70000000, scratchpad | valid | dirty | global, valid | dirty | global);

    const EeTranslation low = cpu.translate(0x70000010);
    const EeTranslation high = cpu.translate(0x70003FFC);

    CHECK(low.scratchpad);
    CHECK(low.address == 0x10);
    CHECK(high.scratchpad);
    CHECK(high.address == 0x3FFC);
    CHECK(cpu.fault(0x70004000) == EeMmuFault::TlbRefill);
}

TEST_CASE("the scratchpad is separate from RAM") {
    Cpu cpu;
    cpu.map(0, 0x70000000, scratchpad | valid | dirty | global, valid | dirty | global);
    cpu.set(2, 0x70000040);
    cpu.set(3, 0x5151);

    cpu.run({store_word(3, 2), load_word(4, 2)});

    CHECK(cpu.reg(4) == 0x5151);
    CHECK(cpu.state.scratchpad[0x40] == 0x51);
    CHECK(cpu.bus.read<u32>(0x40) == 0);
}

TEST_CASE("tlbwi and tlbr round trip") {
    Cpu cpu;
    cpu.cop(cop0::index) = 9;
    cpu.cop(cop0::entry_hi) = 0x00100000 | 0x33;
    cpu.cop(cop0::entry_lo0) = entry_lo(0x00300000, valid | dirty | global);
    cpu.cop(cop0::entry_lo1) = entry_lo(0x00500000, valid | global);

    cpu.run({tlbwi});

    cpu.cop(cop0::entry_hi) = 0;
    cpu.cop(cop0::entry_lo0) = 0;
    cpu.cop(cop0::entry_lo1) = 0;
    cpu.state.jump_to(kernel_code);
    cpu.run({tlbr});

    CHECK(cpu.cop(cop0::entry_hi) == (0x00100000 | 0x33));
    CHECK(cpu.cop(cop0::entry_lo0) == entry_lo(0x00300000, valid | dirty | global));
    CHECK(cpu.cop(cop0::entry_lo1) == entry_lo(0x00500000, valid | global));
}

TEST_CASE("tlbr returns VPN2 masked by the page size") {
    Cpu cpu;
    cpu.map(4, 0x01006000, 0, 0, 0x00006000);
    cpu.cop(cop0::index) = 4;

    cpu.run({tlbr});

    CHECK(cpu.cop(cop0::entry_hi) == 0x01000000);
    CHECK(cpu.cop(cop0::page_mask) == 0x00006000);
}

TEST_CASE("a scratchpad entry reads back as cached, whatever was written") {
    const u32 field = GENERATE(0u, 2u, 3u, 7u);
    Cpu cpu;
    cpu.map(0, 0x70000000, scratchpad | (field << 3) | valid | global,
            (field << 3) | valid | global);
    cpu.cop(cop0::index) = 0;

    cpu.run({tlbr});

    CHECK(((cpu.cop(cop0::entry_lo0) >> 3) & 7) == 3);
    CHECK(((cpu.cop(cop0::entry_lo1) >> 3) & 7) == 3);
}

TEST_CASE("a cache field that names no mode reads back as uncached") {
    const u32 field = GENERATE(range(0u, 8u));
    Cpu cpu;
    cpu.map(0, 0x78000000, (field << 3) | valid | global, (field << 3) | valid | global);
    cpu.cop(cop0::index) = 0;

    cpu.run({tlbr});

    CHECK(((cpu.cop(cop0::entry_lo0) >> 3) & 7) == (field == 3 || field == 7 ? field : 2));
}

TEST_CASE("a remembered page ends when the TLB changes") {
    Cpu cpu;
    cpu.bus.write<u32>(0x00300000, 111);
    cpu.bus.write<u32>(0x00380000, 222);
    cpu.set(1, data_base);

    cpu.map(5, data_base, entry_lo(0x00300000, valid | global), 0);
    cpu.run({load_word(2, 1)});
    CHECK(cpu.reg(2) == 111);

    cpu.map(5, data_base, entry_lo(0x00380000, valid | global), 0);
    cpu.state.jump_to(kernel_code);
    cpu.run({load_word(2, 1)});
    CHECK(cpu.reg(2) == 222);
}

TEST_CASE("a remembered page ends when the ASID changes") {
    Cpu cpu;
    cpu.set(1, data_base);
    cpu.map(5, data_base | 7, entry_lo(0x00300000, valid), 0);
    cpu.cop(cop0::entry_hi) = 7;

    cpu.run({load_word(2, 1)});
    REQUIRE(cpu.state.pc == kernel_code + 4);

    cpu.cop(cop0::entry_hi) = 8;
    cpu.state.jump_to(kernel_code);
    cpu.run({load_word(2, 1)});

    CHECK(exc_code(cpu.state) == 2);
}

TEST_CASE("a remembered page ends when the mode changes") {
    Cpu cpu;
    cpu.bus.write<u32>(data_base, 111);
    cpu.bus.write<u32>(0x00300000, 222);
    cpu.set(1, data_base);
    cpu.map(5, data_base, entry_lo(0x00300000, valid | global), 0);

    cpu.cop(cop0::status) = cop0::status_erl; // ERL leaves kuseg unmapped.
    cpu.run({load_word(2, 1)});
    CHECK(cpu.reg(2) == 111);

    cpu.cop(cop0::status) = 0;
    cpu.state.jump_to(kernel_code);
    cpu.run({load_word(2, 1)});
    CHECK(cpu.reg(2) == 222);
}

TEST_CASE("a page remembered for a load still faults on a store") {
    Cpu cpu;
    cpu.set(1, data_base);
    cpu.map(5, data_base, entry_lo(0x00300000, valid | global), 0); // Not dirty.

    cpu.run({load_word(2, 1), store_word(2, 1)});

    CHECK(exc_code(cpu.state) == 1);
}

TEST_CASE("tlbwr writes the entry Random selects") {
    Cpu cpu;
    cpu.cop(cop0::random) = 21;
    cpu.cop(cop0::entry_hi) = 0x00100000;
    cpu.cop(cop0::entry_lo0) = entry_lo(0x00300000, valid | global);
    cpu.cop(cop0::entry_lo1) = entry_lo(0x00300000, valid | global);

    cpu.run({tlbwr});

    // Random has already moved on by the time the instruction runs.
    CHECK(cpu.state.tlb[20].vpn2 == 0x00100000);
}

TEST_CASE("tlbp finds a match or sets the high bit") {
    Cpu cpu;
    cpu.map(11, 0x00100000 | 5, 0, 0);

    SECTION("match") {
        cpu.cop(cop0::entry_hi) = 0x00100000 | 5;
        cpu.run({tlbp});
        CHECK(cpu.cop(cop0::index) == 11);
    }
    SECTION("different ASID") {
        cpu.cop(cop0::entry_hi) = 0x00100000 | 6;
        cpu.run({tlbp});
        CHECK(cpu.cop(cop0::index) == 0x80000000);
    }
}

TEST_CASE("Random counts down from 47 to Wired, then wraps") {
    Cpu cpu;
    cpu.cop(cop0::wired) = 45;
    cpu.cop(cop0::random) = 47;

    tick_ee_cycle(cpu.state);
    CHECK(cpu.cop(cop0::random) == 46);

    tick_ee_cycle(cpu.state);
    CHECK(cpu.cop(cop0::random) == 45);

    tick_ee_cycle(cpu.state);
    CHECK(cpu.cop(cop0::random) == 47);
}

TEST_CASE("writing Wired resets Random") {
    Cpu cpu;
    cpu.cop(cop0::random) = 10;
    cpu.set(3, 4);

    cpu.run({0x40833000}); // MTC0 $3, Wired

    CHECK(cpu.cop(cop0::wired) == 4);
    CHECK(cpu.cop(cop0::random) == 47);
}

// As our console has them (scripts/fpu-probe --set counters).
TEST_CASE("the performance group: PCCR's bits, the counters by even and odd, and cycles") {
    EeState state;
    state.reset();
    const auto low_bits = [](u32 number, bool counter) { return number << 1 | (counter ? 1 : 0); };

    write_cop0(state, cop0::perf, low_bits(0, false), 0x7FFFFFFF);
    CHECK(read_cop0(state, cop0::perf, low_bits(31, false)) == 0x000FFBFE); // By any number
    write_cop0(state, cop0::perf, low_bits(1, false), 0); // An odd one writes nothing
    CHECK(read_cop0(state, cop0::perf, low_bits(0, false)) == 0x000FFBFE);
    write_cop0(state, cop0::perf, low_bits(30, false), 0);
    CHECK(read_cop0(state, cop0::perf, low_bits(0, false)) == 0);

    write_cop0(state, cop0::perf, low_bits(30, true), 4);
    write_cop0(state, cop0::perf, low_bits(31, true), 5);
    CHECK(read_cop0(state, cop0::perf, low_bits(0, true)) == 4);
    CHECK(read_cop0(state, cop0::perf, low_bits(1, true)) == 5);

    // Counter 0 counts cycles in the kernel's mode, which a reset leaves the EE in by ERL, and
    // stops with CTE; counter 1, for user mode only, stays.
    write_cop0(state, cop0::perf, low_bits(0, true), 0);
    write_cop0(state, cop0::perf, low_bits(0, false),
               0x80000000 | 1u << 1 | 1u << 5 | 1u << 14 | 1u << 15);
    advance_ee_cycles(state, 100);
    CHECK(read_cop0(state, cop0::perf, low_bits(0, true)) == 100);
    CHECK(read_cop0(state, cop0::perf, low_bits(1, true)) == 5);
    write_cop0(state, cop0::perf, low_bits(0, false), 0);
    advance_ee_cycles(state, 100);
    CHECK(read_cop0(state, cop0::perf, low_bits(0, true)) == 100);
}

TEST_CASE("TLB registers respect their writable bits") {
    EeState state;

    write_cop0(state, cop0::index, 0, 0xFFFFFFFF);
    CHECK(state.cop0[cop0::index] == 0x3F);

    const u32 random = state.cop0[cop0::random];
    write_cop0(state, cop0::random, 0, 3);
    CHECK(state.cop0[cop0::random] == random);

    write_cop0(state, cop0::entry_lo0, 0, 0xFFFFFFFF);
    CHECK(state.cop0[cop0::entry_lo0] == 0x83FFFFFF);

    write_cop0(state, cop0::entry_lo1, 0, 0xFFFFFFFF);
    CHECK(state.cop0[cop0::entry_lo1] == 0x03FFFFFF);

    write_cop0(state, cop0::page_mask, 0, 0xFFFFFFFF);
    CHECK(state.cop0[cop0::page_mask] == 0x01FFE000);

    write_cop0(state, cop0::entry_hi, 0, 0xFFFFFFFF);
    CHECK(state.cop0[cop0::entry_hi] == 0xFFFFE0FF);

    state.cop0[cop0::context] = 0x12340;
    write_cop0(state, cop0::context, 0, 0xFFFFFFFF);
    CHECK(state.cop0[cop0::context] == (0xFF800000 | 0x12340));
}

TEST_CASE("the upper Random bound follows reset") {
    const EeState state;

    CHECK(state.cop0[cop0::random] == 47);
    CHECK(state.tlb.size() == 48);
    CHECK(state.scratchpad.size() == 16 * 1024);
}

TEST_CASE("a translation says how the caches treat it") {
    Cpu cpu;
    CHECK(cpu.translate(0x80200000).cache == EeCacheMode::Cached);   // kseg0
    CHECK(cpu.translate(0xA0200000).cache == EeCacheMode::Uncached); // kseg1
    cpu.cop(cop0::status) = cop0::status_erl;
    CHECK(cpu.translate(0x00200000).cache == EeCacheMode::Uncached); // kuseg, unmapped by ERL

    cpu.cop(cop0::status) = 0;
    constexpr u32 cached = 3u << 3;
    constexpr u32 accelerated = 7u << 3;
    const auto lo = [](u32 physical, u32 mode) { return ((physical >> 12) << 6) | mode | valid; };
    cpu.map(0, 0x00100000, lo(0x00300000, cached), lo(0x00301000, accelerated));
    cpu.map(1, 0x00200000, lo(0x00400000, uncached), lo(0x00401000, uncached));
    CHECK(cpu.translate(0x00100000).cache == EeCacheMode::Cached);
    CHECK(cpu.translate(0x00101000).cache == EeCacheMode::Accelerated);
    CHECK(cpu.translate(0x00200000).cache == EeCacheMode::Uncached);
}
