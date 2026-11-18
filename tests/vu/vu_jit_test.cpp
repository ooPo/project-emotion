#include "sim/scheduler.h"
#include "vu/vector_unit.h"
#include "vu/vu_core.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <cstring>
#include <random>
#include <vector>

// The VU JIT must leave everything exactly as the interpreter does. These run random programs
// both ways and compare the whole unit.

namespace {

constexpr u32 lower_nop = 0x8000033C;
constexpr u32 upper_nop = 0x000002FF;
constexpr u32 flag_end = 1u << 30;
constexpr u32 flag_load_i = 1u << 31;

u32 field(u32 value, u32 low) {
    return value << low;
}

struct Generator {
    std::mt19937 random;

    u32 pick(u32 count) { return static_cast<u32>(random() % count); }
    u32 registers = 32; // Fewer make more hazards
    u32 reg() { return pick(registers); }
    u32 ireg() { return pick(15); } // VI15 is left for loops to count with
    u32 dest() { return 1 + pick(15); }

    u32 upper() {
        const u32 dest_fields = field(dest(), 21) | field(reg(), 16) | field(reg(), 11);
        static constexpr u32 to_register[] = {0x28, 0x2C, 0x2A, 0x29, 0x2D, 0x00, 0x01, 0x02,
                                              0x03, 0x18, 0x1B, 0x08, 0x0B, 0x1E, 0x1C, 0x22,
                                              0x20, 0x2B, 0x2F, 0x2E, 0x24, 0x25, 0x26, 0x27,
                                              0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17,
                                              0x1D, 0x1F};
        static constexpr u32 special[] = {0x2BC, 0x2BE, 0x0BC, 0x0BF, 0x1BC, 0x1BE, 0x1FD,
                                          0x17C, 0x13C, 0x1FF, 0x2FE, 0x2FD, 0x23C, 0x27E,
                                          0x13D, 0x13E, 0x13F, 0x17D, 0x17E, 0x17F, 0x1FF};
        switch (pick(5)) {
        case 0: return upper_nop;
        case 1:
        case 2: return dest_fields | field(reg(), 6) | to_register[pick(std::size(to_register))];
        default: return dest_fields | special[pick(std::size(special))];
        }
    }

    u32 lower() {
        const u32 imm11 = pick(0x800);
        const u32 group = 0x40u << 25;
        switch (pick(21)) {
        case 16: return group | (pick(2) == 0 ? 0x3BFu : 0x7BFu); // WAITQ or WAITP
        case 17: // ERSQRT or MFP
            return pick(2) == 0 ? group | field(pick(4), 21) | field(reg(), 11) | 0x7BD
                                : group | field(dest(), 21) | field(reg(), 16) | 0x67C;
        case 18: // FMAND, FMEQ or FMOR
            return (std::array{0x1Au, 0x18u, 0x1Bu}[pick(3)] << 25) | field(ireg(), 16) |
                   field(ireg(), 11);
        case 19: // FSAND, FCGET, FSEQ or FSOR, or FCEQ, FCAND or FCOR
            switch (pick(7)) {
            case 0: return (0x16u << 25) | field(ireg(), 16) | pick(0x1000);
            case 1: return (0x1Cu << 25) | field(ireg(), 16);
            case 2: return (0x14u << 25) | field(ireg(), 16) | pick(0x1000);
            case 3: return (0x17u << 25) | field(ireg(), 16) | pick(0x1000);
            default: return (std::array{0x10u, 0x12u, 0x13u}[pick(3)] << 25) | pick(0x1000000);
            }
        case 20: // FCSET, or FSSET, which sets the sticky flags
            return pick(2) == 0 ? (0x11u << 25) | pick(0x1000000)
                                : (0x15u << 25) | field(pick(2), 21) | pick(0x800);
        case 0: return lower_nop;
        case 1: return field(dest(), 21) | field(reg(), 16) | field(ireg(), 11) | imm11; // LQ
        case 2:                                                                          // SQ
            return (0x01u << 25) | field(dest(), 21) | field(ireg(), 16) | field(reg(), 11) | imm11;
        case 3: return (0x08u << 25) | field(ireg(), 16) | field(ireg(), 11) | imm11; // IADDIU
        case 4: return (0x09u << 25) | field(ireg(), 16) | field(ireg(), 11) | imm11; // ISUBIU
        case 5: // IADD, ISUB, IAND or IOR
            return group | field(ireg(), 16) | field(ireg(), 11) | field(ireg(), 6) |
                   (0x30 + std::array{0u, 1u, 4u, 5u}[pick(4)]);
        case 6: return group | field(dest(), 21) | field(reg(), 16) | field(reg(), 11) | 0x33C;
        case 7: return group | field(dest(), 21) | field(reg(), 16) | field(reg(), 11) | 0x33D;
        case 8: return group | field(dest(), 21) | field(reg(), 16) | field(ireg(), 11) | 0x37C;
        case 9: return group | field(dest(), 21) | field(ireg(), 16) | field(reg(), 11) | 0x37D;
        case 10: // DIV, SQRT or RSQRT
            return group | field(pick(4), 23) | field(pick(4), 21) | field(reg(), 16) |
                   field(reg(), 11) | (0x3BC + pick(3));
        case 11: return group | field(pick(4), 21) | field(ireg(), 16) | field(reg(), 11) | 0x3FC;
        case 12: return group | field(dest(), 21) | field(reg(), 16) | field(ireg(), 11) | 0x3FD;
        case 15: // ILWR or ISWR
            return group | field(dest(), 21) | field(ireg(), 16) | field(ireg(), 11) |
                   (pick(2) == 0 ? 0x3FEu : 0x3FFu);
        case 13:
            return (0x04u << 25) | field(dest(), 21) | field(ireg(), 16) | field(ireg(), 11) |
                   imm11;
        case 14: return group | field(dest(), 21) | field(reg(), 16) | field(reg(), 11) | 0x73C;
        default:
            return (0x05u << 25) | field(dest(), 21) | field(ireg(), 16) | field(ireg(), 11) |
                   imm11;
        }
    }

    u32 value() {
        // Now and then zero's exponent or the largest, which FTOI, CLIP and MAX treat apart.
        const u32 kind = pick(16);
        const u32 exponent = kind == 0 ? 0 : kind == 1 ? 255 : 110 + pick(40);
        return (random() & 0x80000000) | (exponent << 23) | (random() & 0x7FFFFF);
    }
};

struct Machine {
    Scheduler scheduler;
    VectorUnits units;
    VuCore core{scheduler, units, 1};

    void load(const std::vector<std::pair<u32, u32>>& program) {
        for (std::size_t i = 0; i < program.size(); ++i) {
            const u32 lower = program[i].first;
            const u32 upper = program[i].second;
            std::memcpy(units.vu1().code().bytes().data() + i * 8, &lower, 4);
            std::memcpy(units.vu1().code().bytes().data() + i * 8 + 4, &upper, 4);
        }
    }
};

void check_same(Machine& a, Machine& b) {
    const VuRegisters& x = a.units.vu1().registers();
    const VuRegisters& y = b.units.vu1().registers();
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
    const auto data_a = a.units.vu1().data().bytes();
    const auto data_b = b.units.vu1().data().bytes();
    CHECK(std::memcmp(data_a.data(), data_b.data(), data_a.size()) == 0);
}

} // namespace

TEST_CASE("the VU JIT leaves everything as the interpreter does") {
    // With exact floats it calls the same arithmetic; with fast ones it has its own, which must
    // give the same bits as the interpreter's.
    const bool exact = GENERATE(true, false);
    use_exact_vu_floats(exact);
    INFO((exact ? "exact" : "fast") << " floats");
    // Run in bursts by the scheduler, or to the end at once, as the EE waiting for VU0 does; and
    // in bursts of a few cycles, as a VIF writing as it goes makes them, so that blocks stop
    // partway, before any pair, as stepping would.
    const bool finishing = GENERATE(false, true);
    const bool short_bursts = !finishing && GENERATE(false, true);
    INFO((finishing ? "finished at once" : short_bursts ? "run in short bursts" : "run in bursts"));
    for (u32 seed = 1; seed <= 600; ++seed) {
        INFO("seed " << seed);
        Generator generate{std::mt19937{seed}};
        generate.registers = seed > 300 ? 6 : 32;

        // Straight-line pairs, with I loads among them, and sometimes a loop back over them.
        std::vector<std::pair<u32, u32>> program;
        const u32 length = 4 + generate.pick(60);
        for (u32 i = 0; i < length; ++i) {
            if (generate.pick(10) == 0) {
                program.push_back({generate.value(), generate.upper() | flag_load_i});
            } else {
                program.push_back({generate.lower(), generate.upper()});
            }
        }
        if (seed % 3 == 0 || seed > 300) {
            // VI15 counts down from 3, back to the start: IBNE VI15, VI0, start.
            program.insert(program.begin(),
                           {(0x08u << 25) | field(15, 16) | 3, upper_nop}); // IADDIU VI15, VI0, 3
            const u32 back = static_cast<u32>(-static_cast<s32>(program.size())) & 0x7FF;
            // Arithmetic beside them too, which the next pass's first pairs may wait for.
            program.push_back(
                {(0x09u << 25) | field(15, 16) | field(15, 11) | 1, generate.upper()});
            program.push_back(
                {(0x29u << 25) | field(0, 16) | field(15, 11) | back, generate.upper()});
            program.push_back({lower_nop, generate.upper()});
        }
        program.push_back({lower_nop, upper_nop | flag_end});
        program.push_back({lower_nop, upper_nop});

        Machine interpreted;
        Machine compiled;
        compiled.core.use_jit(true);
        for (Machine* m : {&interpreted, &compiled}) {
            m->load(program);
        }

        VuRegisters& registers = interpreted.units.vu1().registers();
        for (u32 reg = 1; reg < 32; ++reg) {
            registers.vf[reg] = {generate.value(), generate.value(), generate.value(),
                                 generate.value()};
        }
        for (u32 reg = 1; reg < 16; ++reg) {
            registers.vi[reg] = static_cast<u16>(generate.pick(0x400));
        }
        registers.acc = {generate.value(), generate.value(), generate.value(), generate.value()};
        registers.i = generate.value();
        registers.q = generate.value();
        compiled.units.vu1().registers() = registers;
        auto data = interpreted.units.vu1().data().bytes();
        for (std::size_t i = 0; i < data.size(); i += 4) {
            const u32 value = generate.value();
            std::memcpy(data.data() + i, &value, 4);
        }
        std::memcpy(compiled.units.vu1().data().bytes().data(), data.data(), data.size());

        for (Machine* m : {&interpreted, &compiled}) {
            if (short_bursts) {
                m->core.next_write = [m, seed]() -> std::optional<Tick> {
                    const u64 cycles = 1 + (m->scheduler.now() / ticks_per_ee_cycle + seed) % 5;
                    return m->scheduler.now() + cycles * ticks_per_ee_cycle;
                };
            }
            m->core.start(0);
            if (finishing) {
                m->core.finish();
            }
            m->scheduler.run_until(100'000 * ticks_per_ee_cycle);
            REQUIRE_FALSE(m->core.running());
        }
        check_same(interpreted, compiled);
    }
    use_exact_vu_floats(true);
}

TEST_CASE("compiled VU code runs no further into a burst than the interpreter, before a VIF writes") {
    // A loop adds up a word of data memory 64 times, while a writer, as VIF1 does, brings the
    // program up to its time and changes that word partway through. Each loop pass is one block;
    // run whole past the write's time, it would add the old value where the interpreter adds the
    // new (Shadow of the Colossus's opening went a different way compiled).
    const std::vector<std::pair<u32, u32>> program = {
        {0x80031FF2 /* IADDI VI3, VI3, -1 */, upper_nop},
        {0x09010000 /* ILW.x VI1, 0(VI0) */, upper_nop},
        {0x800110B0 /* IADD VI2, VI2, VI1 */, upper_nop},
        {0x52001FFC /* IBNE VI3, VI0, back to the start */, upper_nop},
        {lower_nop, upper_nop},
        {lower_nop, upper_nop | flag_end},
        {lower_nop, upper_nop},
    };
    for (const u32 write_at : {37u, 101u, 150u, 203u}) {
        INFO("write at cycle " << write_at);
        std::array<u16, 2> totals{};
        std::array<u64, 2> cycles{};
        for (const bool jit : {false, true}) {
            Machine m;
            m.core.use_jit(jit);
            m.load(program);
            m.units.vu1().registers().vi[3] = 64;
            std::memset(m.units.vu1().data().bytes().data(), 0, 16);
            m.units.vu1().data().bytes()[0] = 1;
            const Tick time = write_at * ticks_per_ee_cycle;
            bool written = false;
            m.core.next_write = [&]() -> std::optional<Tick> {
                return written ? std::nullopt : std::optional<Tick>{time};
            };
            const EventType write = m.scheduler.register_event("write", [&](u32) {
                m.core.catch_up(time);
                m.units.vu1().data().bytes()[0] = 100;
                written = true;
            });
            m.scheduler.schedule(time, write);
            m.core.start(0);
            m.scheduler.run_until(100'000 * ticks_per_ee_cycle);
            REQUIRE_FALSE(m.core.running());
            totals[jit] = m.units.vu1().registers().vi[2];
            cycles[jit] = m.units.vu1().registers().cycle;
        }
        CHECK(totals[0] == totals[1]);
        CHECK(cycles[0] == cycles[1]);
        CHECK(totals[0] > 64); // The write landed partway through
    }
}
