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
    u32 registers = 32;       // Fewer make more hazards
    bool status_tests = true; // FSAND, FSEQ and FSOR among the lower instructions
    bool waits = false;       // A third of lower instructions from waiting_lower()
    u32 reg() { return pick(registers); }
    u32 ireg() { return pick(15); } // VI15 is left for loops to count with
    u32 dest() { return 1 + pick(15); }

    u32 upper() {
        const u32 dest_fields = field(dest(), 21) | field(reg(), 16) | field(reg(), 11);
        static constexpr u32 to_register[] = {0x28, 0x2C, 0x2A, 0x29, 0x2D, 0x00, 0x01, 0x02, 0x03,
                                              0x18, 0x1B, 0x08, 0x0B, 0x1E, 0x1C, 0x22, 0x20, 0x2B,
                                              0x2F, 0x2E, 0x24, 0x25, 0x26, 0x27, 0x10, 0x11, 0x12,
                                              0x13, 0x14, 0x15, 0x16, 0x17, 0x1D, 0x1F};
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

    // The instructions that make a pair wait a long time, and the flag tests that may come
    // just after one: a division or WAITQ, an EFU instruction or WAITP, and a test of each flag.
    // Random programs meet a test within three pairs of a long wait rarely, and it was there
    // that the flags' history lost an entry until 2026-12-01.
    u32 waiting_lower() {
        const u32 group = 0x40u << 25;
        switch (pick(9)) {
        case 0:
        case 1: // DIV, SQRT or RSQRT
            return group | field(pick(4), 23) | field(pick(4), 21) | field(reg(), 16) |
                   field(reg(), 11) | (0x3BC + pick(3));
        case 2: return group | 0x3BFu;                                        // WAITQ
        case 3: return group | field(pick(4), 21) | field(reg(), 11) | 0x7BD; // ERSQRT
        case 4: return group | 0x7BFu;                                        // WAITP
        case 5:                                                               // FMAND, FMEQ or FMOR
            return (std::array{0x1Au, 0x18u, 0x1Bu}[pick(3)] << 25) | field(ireg(), 16) |
                   field(ireg(), 11);
        case 6: return (0x1Cu << 25) | field(ireg(), 16); // FCGET
        case 7:                                           // FCEQ, FCAND or FCOR
            return (std::array{0x10u, 0x12u, 0x13u}[pick(3)] << 25) | pick(0x1000000);
        default: // FSAND, FSEQ or FSOR, or FCGET where the status isn't tested
            return status_tests ? (std::array{0x16u, 0x14u, 0x17u}[pick(3)] << 25) |
                                      field(ireg(), 16) | pick(0x1000)
                                : (0x1Cu << 25) | field(ireg(), 16);
        }
    }

    u32 lower() {
        if (waits && pick(3) == 0) {
            return waiting_lower();
        }
        const u32 imm11 = pick(0x800);
        const u32 group = 0x40u << 25;
        switch (pick(21)) {
        case 16: return group | (pick(2) == 0 ? 0x3BFu : 0x7BFu); // WAITQ or WAITP
        case 17:                                                  // ERSQRT or MFP
            return pick(2) == 0 ? group | field(pick(4), 21) | field(reg(), 11) | 0x7BD
                                : group | field(dest(), 21) | field(reg(), 16) | 0x67C;
        case 18: // FMAND, FMEQ or FMOR
            return (std::array{0x1Au, 0x18u, 0x1Bu}[pick(3)] << 25) | field(ireg(), 16) |
                   field(ireg(), 11);
        case 19: // FSAND, FCGET, FSEQ or FSOR, or FCEQ, FCAND or FCOR
            switch (status_tests ? pick(7) : 1 + pick(6) / 2 * 3) {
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
    explicit Machine(u32 unit) : index{unit} {}

    u32 index;
    Scheduler scheduler;
    VectorUnits units;
    VuCore core{scheduler, units, index};

    VectorUnit& unit() { return index == 0 ? units.vu0() : units.vu1(); }

    void load(const std::vector<std::pair<u32, u32>>& program) {
        for (std::size_t i = 0; i < program.size(); ++i) {
            const u32 lower = program[i].first;
            const u32 upper = program[i].second;
            std::memcpy(unit().code().bytes().data() + i * 8, &lower, 4);
            std::memcpy(unit().code().bytes().data() + i * 8 + 4, &upper, 4);
        }
    }
};

// The status's bits that must match: all, but with lazy flags, which don't keep the sticky ones.
u32 status_compared = ~u32{0};

void check_same(VectorUnit& a, VectorUnit& b) {
    const VuRegisters& x = a.registers();
    const VuRegisters& y = b.registers();
    for (u32 reg = 0; reg < 32; ++reg) {
        INFO("VF" << reg);
        CHECK(x.vf[reg] == y.vf[reg]);
    }
    CHECK(x.vi == y.vi);
    CHECK(x.acc == y.acc);
    CHECK(x.q == y.q);
    CHECK(x.p == y.p);
    CHECK(x.i == y.i);
    CHECK((x.status & status_compared) == (y.status & status_compared));
    CHECK(x.mac == y.mac);
    CHECK(x.clipping == y.clipping);
    CHECK(x.tpc == y.tpc);
    CHECK(x.cycle == y.cycle); // The same stalls
    const auto data_a = a.data().bytes();
    const auto data_b = b.data().bytes();
    CHECK(std::memcmp(data_a.data(), data_b.data(), data_a.size()) == 0);
}

// VU0's programs reach VU1's registers through its data, so both units are compared.
void check_same(Machine& a, Machine& b) {
    {
        INFO("VU0");
        check_same(a.units.vu0(), b.units.vu0());
    }
    INFO("VU1");
    check_same(a.units.vu1(), b.units.vu1());
}

} // namespace

TEST_CASE("the VU JIT leaves everything as the interpreter does") {
    // With exact floats it calls the same arithmetic; with fast ones it has its own, which must
    // give the same bits as the interpreter's.
    // And with the realtime machine's fast outer products, which both must do alike.
    // And with its lazy flags, which leave everything alike but the status's sticky bits: MAC
    // and the status's own four at every test and at the end, so what a test of MAC writes,
    // and all that follows from it. Tests of the status, which read the sticky bits, are left
    // out of those programs.
    const int floats = GENERATE(0, 1, 2, 3);
    const bool exact = floats == 0;
    const bool lazy = floats == 3;
    use_exact_vu_floats(exact);
    use_fast_outer_products(floats == 2);
    use_lazy_vu_flags(lazy);
    status_compared = lazy ? ~u32{0xFC0} : ~u32{0};
    INFO((exact         ? "exact"
          : floats == 1 ? "fast"
          : floats == 2 ? "fast, outer products too"
                        : "fast, flags only where read")
         << " floats");
    // Run in bursts by the scheduler, or to the end at once, as the EE waiting for VU0 does; and
    // in bursts of a few cycles, as a VIF writing as it goes makes them, which compiled blocks
    // run past, ending where stepping does.
    const bool finishing = GENERATE(false, true);
    const bool short_bursts = !finishing && GENERATE(false, true);
    INFO((finishing ? "finished at once" : short_bursts ? "run in short bursts" : "run in bursts"));
    // VU0's data has VU1's registers at quadwords 0x400 to 0x43F, which its programs reach now
    // and then.
    const u32 index = GENERATE(1u, 0u);
    INFO("VU" << index);
    for (u32 seed = 1; seed <= 600; ++seed) {
        INFO("seed " << seed);
        Generator generate{std::mt19937{seed}};
        generate.status_tests = !lazy;
        generate.registers = seed > 300 ? 6 : 32;
        generate.waits = seed % 4 == 1;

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

        Machine interpreted{index};
        Machine compiled{index};
        compiled.core.use_jit(true);
        for (Machine* m : {&interpreted, &compiled}) {
            m->load(program);
        }

        VuRegisters& registers = interpreted.unit().registers();
        for (u32 reg = 1; reg < 32; ++reg) {
            registers.vf[reg] = {generate.value(), generate.value(), generate.value(),
                                 generate.value()};
        }
        for (u32 reg = 1; reg < 16; ++reg) {
            registers.vi[reg] = static_cast<u16>(index == 0 && generate.pick(2) == 0
                                                     ? vu0_window_start - 0x40 + generate.pick(0xC0)
                                                     : generate.pick(0x400));
        }
        registers.acc = {generate.value(), generate.value(), generate.value(), generate.value()};
        registers.i = generate.value();
        registers.q = generate.value();
        compiled.unit().registers() = registers;
        auto data = interpreted.unit().data().bytes();
        for (std::size_t i = 0; i < data.size(); i += 4) {
            const u32 value = generate.value();
            std::memcpy(data.data() + i, &value, 4);
        }
        std::memcpy(compiled.unit().data().bytes().data(), data.data(), data.size());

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
    use_fast_outer_products(false);
    use_lazy_vu_flags(false);
    status_compared = ~u32{0};
}

// The flags a test sees, worked out the plain way: from a list of every pair's flags, none ever
// dropped, by the rule the console gave (docs/hardware/vu-hardware.md, "Flags"): a test sees the
// flags as the last pair to end four cycles or more before it left them. The interpreter keeps
// eight entries in a ring instead, and until 2026-12-01 lost the one a test needed after a long
// wait. Here every prefix of a straight-line program is run by the interpreter, which gives
// each pair's cycle and flags, and each flag test's result is set beside what the list gives.
//
// FCSET and FSSET write the flags at once, for tests already under way too, as the interpreter
// has it; that isn't measured.
TEST_CASE("a VU's flag tests see what a history that drops nothing gives") {
    use_exact_vu_floats(true);
    struct Flags {
        u64 stamp;
        u32 mac;
        u32 status;
        u32 clipping;
    };
    u32 tests_checked = 0;
    u32 after_waits = 0;
    for (u32 seed = 1; seed <= 400; ++seed) {
        INFO("seed " << seed);
        Generator generate{std::mt19937{seed}};
        generate.waits = true;
        generate.registers = seed > 200 ? 6 : 32;

        std::vector<std::pair<u32, u32>> program{{lower_nop, upper_nop}};
        const u32 length = 6 + generate.pick(40);
        for (u32 i = 0; i < length; ++i) {
            program.push_back({generate.lower(), generate.upper()});
        }

        VuRegisters start{};
        for (u32 reg = 1; reg < 32; ++reg) {
            start.vf[reg] = {generate.value(), generate.value(), generate.value(),
                             generate.value()};
        }
        for (u32 reg = 1; reg < 16; ++reg) {
            start.vi[reg] = static_cast<u16>(generate.pick(0x400));
        }
        start.acc = {generate.value(), generate.value(), generate.value(), generate.value()};
        start.q = generate.value();
        start.mac = generate.pick(0x10000);
        start.status = generate.pick(0x1000);
        start.clipping = generate.pick(0x1000000);

        // The unit's registers after pairs 0 to k, for each k: pair 0 does nothing, and the
        // rest come from running the program with its end marked a pair earlier.
        std::vector<VuRegisters> after(program.size());
        after[0] = start;
        after[0].cycle = 1;
        for (std::size_t k = 1; k < program.size(); ++k) {
            std::vector<std::pair<u32, u32>> prefix(program.begin(), program.begin() + k + 1);
            prefix[k - 1].second |= flag_end;
            Machine machine{1};
            machine.load(prefix);
            machine.unit().registers() = start;
            machine.core.start(0);
            machine.scheduler.run_until(100'000 * ticks_per_ee_cycle);
            REQUIRE_FALSE(machine.core.running());
            after[k] = machine.unit().registers();
        }

        Flags first{0, start.mac, start.status, start.clipping};
        std::vector<Flags> history;
        for (std::size_t k = 0; k < program.size(); ++k) {
            const u32 raw = program[k].first;
            const u32 opcode = raw >> 25;
            const u32 it = (raw >> 16) & 0x1F;
            const u32 is = (raw >> 11) & 0x1F;
            const u32 imm12 = ((raw >> 21 & 1) != 0 ? 0x800u : 0) | (raw & 0x7FF);
            const u32 imm24 = raw & 0xFFFFFF;
            const bool reads = opcode == 0x10 || opcode == 0x12 || opcode == 0x13 ||
                               opcode == 0x14 || opcode == 0x16 || opcode == 0x17 ||
                               opcode == 0x18 || opcode == 0x1A || opcode == 0x1B || opcode == 0x1C;
            if (k > 0 && reads) {
                // The last pair to have ended four cycles or more before this one reads.
                const u64 read_at = after[k].cycle - 1;
                const Flags* seen = &first;
                for (const Flags& entry : history) {
                    if (entry.stamp + 4 <= read_at + 1) {
                        seen = &entry;
                    }
                }
                const u32 operand = after[k - 1].vi[is];
                u32 target = it;
                u32 result = 0;
                switch (opcode) {
                case 0x10:
                    target = 1;
                    result = (seen->clipping & 0xFFFFFF) == imm24;
                    break;
                case 0x12:
                    target = 1;
                    result = (seen->clipping & imm24) != 0;
                    break;
                case 0x13:
                    target = 1;
                    result = ((seen->clipping | imm24) & 0xFFFFFF) == 0xFFFFFF;
                    break;
                case 0x14: result = (seen->status & 0xFFF) == imm12; break;
                case 0x16: result = seen->status & 0xFFF & imm12; break;
                case 0x17: result = (seen->status & 0xFFF) | imm12; break;
                case 0x18: result = (seen->mac & 0xFFFF) == operand; break;
                case 0x1A: result = seen->mac & operand; break;
                case 0x1B: result = (seen->mac & 0xFFFF) | operand; break;
                default: result = seen->clipping & 0xFFF; break;
                }
                if (target != 0) {
                    INFO("pair " << k << ", opcode " << opcode << ", read at cycle " << read_at
                                 << ", flags from the pair ending at " << seen->stamp);
                    CHECK(after[k].vi[target] == static_cast<u16>(result));
                    ++tests_checked;
                    after_waits += after[k].cycle - after[k - 1].cycle > 4 ||
                                   (k > 1 && after[k - 1].cycle - after[k - 2].cycle > 4) ||
                                   (k > 2 && after[k - 2].cycle - after[k - 3].cycle > 4);
                }
            }
            if (k > 0 && opcode == 0x11) { // FCSET
                first.clipping = imm24;
                for (Flags& entry : history) {
                    entry.clipping = imm24;
                }
            }
            if (k > 0 && opcode == 0x15) { // FSSET: the sticky flags, bits 6 to 11
                const u32 status = (after[k - 1].status & ~0xFC0u) | (imm12 & 0xFC0);
                first.status = status;
                for (Flags& entry : history) {
                    entry.status = status;
                }
            }
            history.push_back({after[k].cycle, after[k].mac, after[k].status, after[k].clipping});
        }
    }
    // Enough of them, and enough just after a long wait, to mean something.
    CHECK(tests_checked > 2000);
    CHECK(after_waits > 300);
    INFO(tests_checked << " tests, " << after_waits << " within three pairs of a wait");
    use_exact_vu_floats(true);
}
