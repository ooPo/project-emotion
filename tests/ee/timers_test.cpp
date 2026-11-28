#include "ee/ee_intc.h"
#include "ee/ee_timers.h"
#include "machine/ps2.h"

#include <catch2/catch_test_macros.hpp>
#include <initializer_list>
#include <vector>

namespace {

constexpr u32 t0_count = 0x10000000;
constexpr u32 t0_mode = 0x10000010;
constexpr u32 t0_compare = 0x10000020;
constexpr u32 t0_hold = 0x10000030;
constexpr u32 t2_mode = 0x10001010;

constexpr u32 clock_16 = 1;
constexpr u32 clock_256 = 2;
constexpr u32 zero_return = 1u << 6;
constexpr u32 enable = 1u << 7;
constexpr u32 compare_interrupt = 1u << 8;
constexpr u32 overflow_interrupt = 1u << 9;
constexpr u32 equal_flag = 1u << 10;
constexpr u32 overflow_flag = 1u << 11;

u128 word(u32 value) {
    u128 result{};
    result.words[0] = value;
    return result;
}

// Advances guest time with events alone, so no CPU is needed.
class Rig {
public:
    Rig() {
        timers.on_interrupt = [this](u32 index) { interrupts.push_back(index); };
    }

    void set(u32 address, u32 value) { timers.write(address, 4, word(value)); }
    u32 get(u32 address) { return timers.read(address, 4).words[0]; }

    void advance_bus_cycles(Tick cycles) {
        target += cycles * ticks_per_bus_cycle;
        scheduler.schedule(target, [] {});
        scheduler.run_until(target + 1);
    }

    Scheduler scheduler;
    EeTimers timers{scheduler};
    std::vector<u32> interrupts;
    Tick target = 0;
};

} // namespace

TEST_CASE("a stopped timer doesn't count") {
    Rig rig;

    rig.advance_bus_cycles(1000);

    CHECK(rig.get(t0_count) == 0);
}

TEST_CASE("a count by time says when it next changes, for skipping a loop that polls it") {
    Rig rig;
    CHECK(rig.timers.next_change(t0_count) == IoDevice::never); // Stopped

    rig.set(t0_mode, enable | clock_256);
    rig.advance_bus_cycles(2560 + 100);
    CHECK(rig.get(t0_count) == 10);
    CHECK(rig.timers.next_change(t0_count) == 11 * 256 * ticks_per_bus_cycle);
    CHECK(rig.timers.next_change(t0_mode) == IoDevice::never); // Only writes change it

    rig.set(t0_mode, enable | 3); // H-blanks, which come as events
    CHECK(rig.timers.next_change(t0_count) == IoDevice::never);
}

TEST_CASE("an enabled timer counts bus cycles") {
    Rig rig;
    rig.set(t0_mode, enable);

    rig.advance_bus_cycles(1000);

    CHECK(rig.get(t0_count) == 1000);
}

TEST_CASE("clock dividers slow the count") {
    Rig rig;

    SECTION("16") {
        rig.set(t0_mode, enable | clock_16);
        rig.advance_bus_cycles(1600);
        CHECK(rig.get(t0_count) == 100);
    }
    SECTION("256") {
        rig.set(t0_mode, enable | clock_256);
        rig.advance_bus_cycles(2560);
        CHECK(rig.get(t0_count) == 10);
    }
}

TEST_CASE("partial counts aren't lost between reads") {
    Rig rig;
    rig.set(t0_mode, enable | clock_16);

    for (int i = 0; i < 16; ++i) {
        rig.advance_bus_cycles(1);
        rig.get(t0_count);
    }

    CHECK(rig.get(t0_count) == 1);
}

TEST_CASE("stopping a timer holds its count") {
    Rig rig;
    rig.set(t0_mode, enable);
    rig.advance_bus_cycles(100);

    rig.set(t0_mode, 0);
    rig.advance_bus_cycles(100);

    CHECK(rig.get(t0_count) == 100);
}

TEST_CASE("writing COUNT sets the counter") {
    Rig rig;
    rig.set(t0_mode, enable);
    rig.set(t0_count, 500);

    rig.advance_bus_cycles(10);

    CHECK(rig.get(t0_count) == 510);
}

TEST_CASE("registers keep 16 bits") {
    Rig rig;

    rig.set(t0_count, 0x12345);
    rig.set(t0_compare, 0xABCDE);
    rig.set(t0_hold, 0xF0001);

    CHECK(rig.get(t0_count) == 0x2345);
    CHECK(rig.get(t0_compare) == 0xBCDE);
    CHECK(rig.get(t0_hold) == 1);
}

TEST_CASE("timers are independent") {
    Rig rig;

    rig.set(t2_mode, enable);

    CHECK(rig.get(t2_mode) == enable);
    CHECK(rig.get(t0_mode) == 0);
}

TEST_CASE("a compare match raises an interrupt and a flag") {
    Rig rig;
    rig.set(t0_compare, 100);
    rig.set(t0_mode, enable | compare_interrupt);

    rig.advance_bus_cycles(99);
    CHECK(rig.interrupts.empty());

    rig.advance_bus_cycles(1);
    CHECK(rig.interrupts == std::vector<u32>{0});
    CHECK((rig.get(t0_mode) & equal_flag) != 0);
}

TEST_CASE("without its enable a compare match does nothing") {
    Rig rig;
    rig.set(t0_compare, 100);
    rig.set(t0_mode, enable);

    rig.advance_bus_cycles(200);

    CHECK(rig.interrupts.empty());
    CHECK((rig.get(t0_mode) & equal_flag) == 0);
}

TEST_CASE("a set flag blocks further interrupts until it's cleared") {
    Rig rig;
    rig.set(t0_compare, 100);
    rig.set(t0_mode, enable | zero_return | compare_interrupt);

    rig.advance_bus_cycles(350);
    CHECK(rig.interrupts.size() == 1);

    rig.set(t0_mode, enable | zero_return | compare_interrupt | equal_flag);
    CHECK((rig.get(t0_mode) & equal_flag) == 0);

    rig.advance_bus_cycles(100);
    CHECK(rig.interrupts.size() == 2);
}

TEST_CASE("writing 0 to a flag keeps it") {
    Rig rig;
    rig.set(t0_compare, 10);
    rig.set(t0_mode, enable | compare_interrupt);
    rig.advance_bus_cycles(10);

    rig.set(t0_mode, enable | compare_interrupt);

    CHECK((rig.get(t0_mode) & equal_flag) != 0);
}

TEST_CASE("zero return restarts at the compare value") {
    Rig rig;
    rig.set(t0_compare, 100);
    rig.set(t0_mode, enable | zero_return);

    rig.advance_bus_cycles(130);

    CHECK(rig.get(t0_count) == 30);
}

TEST_CASE("without zero return the count passes the compare value") {
    Rig rig;
    rig.set(t0_compare, 100);
    rig.set(t0_mode, enable);

    rig.advance_bus_cycles(130);

    CHECK(rig.get(t0_count) == 130);
}

TEST_CASE("the counter wraps at 16 bits and can signal it") {
    Rig rig;
    rig.set(t0_count, 0xFFF0);
    rig.set(t0_mode, enable | overflow_interrupt);

    rig.advance_bus_cycles(0x20);

    CHECK(rig.get(t0_count) == 0x10);
    CHECK(rig.interrupts == std::vector<u32>{0});
    CHECK((rig.get(t0_mode) & overflow_flag) != 0);
}

TEST_CASE("a timer keeps wrapping over a long run") {
    Rig rig;
    rig.set(t0_mode, enable);

    rig.advance_bus_cycles(3 * 0x10000 + 7);

    CHECK(rig.get(t0_count) == 7);
}

TEST_CASE("an H-blank clock counts falling lines, not time") {
    Rig rig;
    rig.set(t0_mode, enable | 3);

    rig.advance_bus_cycles(100'000);
    CHECK(rig.get(t0_count) == 0);

    rig.timers.set_gate(EeTimers::Gate::HBlank, true);
    rig.timers.set_gate(EeTimers::Gate::HBlank, false);
    rig.timers.set_gate(EeTimers::Gate::HBlank, true);

    CHECK(rig.get(t0_count) == 2);
}

TEST_CASE("an H-blank clock still reaches its compare value") {
    Rig rig;
    rig.set(t0_compare, 2);
    rig.set(t0_mode, enable | 3 | compare_interrupt);

    rig.timers.set_gate(EeTimers::Gate::HBlank, true);
    CHECK(rig.interrupts.empty());

    rig.timers.set_gate(EeTimers::Gate::HBlank, true);
    CHECK(rig.interrupts.size() == 1);
}

TEST_CASE("gate mode 0 counts only while the gate is low") {
    constexpr u32 gate = 1u << 2;
    Rig rig;
    rig.set(t0_mode, enable | gate);

    rig.advance_bus_cycles(100);
    rig.timers.set_gate(EeTimers::Gate::HBlank, true);
    rig.advance_bus_cycles(100);
    rig.timers.set_gate(EeTimers::Gate::HBlank, false);
    rig.advance_bus_cycles(100);

    CHECK(rig.get(t0_count) == 200);
}

TEST_CASE("gate modes reset the count on their edges") {
    constexpr u32 gate = 1u << 2;
    constexpr u32 vblank_gate = 1u << 3;
    Rig rig;

    SECTION("rising") {
        rig.set(t0_mode, enable | gate | vblank_gate | (1u << 4));
        rig.advance_bus_cycles(100);
        rig.timers.set_gate(EeTimers::Gate::VBlank, false);
        CHECK(rig.get(t0_count) == 100);
        rig.timers.set_gate(EeTimers::Gate::VBlank, true);
        CHECK(rig.get(t0_count) == 0);
    }
    SECTION("falling") {
        rig.set(t0_mode, enable | gate | vblank_gate | (2u << 4));
        rig.advance_bus_cycles(100);
        rig.timers.set_gate(EeTimers::Gate::VBlank, true);
        CHECK(rig.get(t0_count) == 100);
        rig.timers.set_gate(EeTimers::Gate::VBlank, false);
        CHECK(rig.get(t0_count) == 0);
    }
    SECTION("both") {
        rig.set(t0_mode, enable | gate | vblank_gate | (3u << 4));
        rig.advance_bus_cycles(100);
        rig.timers.set_gate(EeTimers::Gate::VBlank, true);
        CHECK(rig.get(t0_count) == 0);
        rig.advance_bus_cycles(100);
        rig.timers.set_gate(EeTimers::Gate::VBlank, false);
        CHECK(rig.get(t0_count) == 0);
    }
}

TEST_CASE("a timer ignores the gate it didn't select") {
    constexpr u32 gate = 1u << 2;
    Rig rig;
    rig.set(t0_mode, enable | gate);

    rig.timers.set_gate(EeTimers::Gate::VBlank, true);
    rig.advance_bus_cycles(100);

    CHECK(rig.get(t0_count) == 100);
}

TEST_CASE("changing COMP moves the pending interrupt") {
    Rig rig;
    rig.set(t0_compare, 100);
    rig.set(t0_mode, enable | compare_interrupt);
    rig.advance_bus_cycles(50);

    rig.set(t0_compare, 60);
    rig.advance_bus_cycles(9);
    CHECK(rig.interrupts.empty());

    rig.advance_bus_cycles(1);
    CHECK(rig.interrupts.size() == 1);
}

TEST_CASE("stopping a timer cancels its pending interrupt") {
    Rig rig;
    rig.set(t0_compare, 100);
    rig.set(t0_mode, enable | compare_interrupt);

    rig.set(t0_mode, compare_interrupt);
    rig.advance_bus_cycles(200);

    CHECK(rig.interrupts.empty());
}

namespace {

constexpr u32 code = 0x00100000;
constexpr u32 kseg1 = 0xA0000000;

constexpr u32 i_type(u32 opcode, u32 rs, u32 rt, u32 immediate) {
    return (opcode << 26) | (rs << 21) | (rt << 16) | (immediate & 0xFFFF);
}

constexpr u32 lui(u32 rt, u32 value) {
    return i_type(0x0F, 0, rt, value);
}

constexpr u32 ori(u32 rt, u32 rs, u32 value) {
    return i_type(0x0D, rs, rt, value);
}

constexpr u32 lw(u32 rt, u32 base, u32 offset) {
    return i_type(0x23, base, rt, offset);
}

constexpr u32 sw(u32 rt, u32 base, u32 offset) {
    return i_type(0x2B, base, rt, offset);
}

constexpr u32 nop = 0;
constexpr u32 spin = 0x1000FFFF;

void place(Ps2& ps2, std::initializer_list<u32> words) {
    u32 address = code;
    for (const u32 value : words) {
        ps2.bus.write<u32>(address, value);
        address += 4;
    }
    ps2.ee.state().cop0[cop0::status] = 0;
    ps2.ee.state().jump_to(kseg1 | code);
}

} // namespace

TEST_CASE("the EE sees timer time as of the reading instruction") {
    Ps2 ps2 = make_ps2();

    // Every instruction takes one EE cycle, and a bus cycle is two.
    place(ps2, {
                   lui(2, 0xB000),
                   ori(3, 0, enable),
                   sw(3, 2, 0x10),
                   nop,
                   nop,
                   nop,
                   nop,
                   lw(4, 2, 0),
                   spin,
                   nop,
               });

    ps2.machine.run_until(100 * ticks_per_ee_cycle);

    // MODE is written on the third cycle and COUNT is read five cycles later.
    CHECK(ps2.ee.state().gpr[4].dwords[0] == 2);
}

TEST_CASE("a timer interrupt reaches the EE through INTC") {
    Ps2 ps2 = make_ps2();
    EeState& state = ps2.ee.state();

    place(ps2, {
                   lui(2, 0xB000),
                   ori(3, 0, 10),
                   sw(3, 2, 0x20),
                   ori(3, 0, enable | compare_interrupt),
                   sw(3, 2, 0x10),
                   spin,
                   nop,
               });
    state.cop0[cop0::status] =
        cop0::status_ie | cop0::status_eie | cop0::status_im2 | cop0::status_bev;
    state.jump_to(kseg1 | code);
    ps2.bus.write<u128>(EeIntc::stat_address, word(0));
    ps2.bus.write<u32>(EeIntc::mask_address, 1u << EeIntc::timer0);

    ps2.machine.run_until(100 * ticks_per_ee_cycle);

    CHECK(state.cop0[cop0::epc] >= (kseg1 | code));
    CHECK(((state.cop0[cop0::cause] >> 2) & 31) == 0);
    CHECK((state.cop0[cop0::cause] & cop0::cause_ip2) != 0);
    CHECK(ps2.bus.read<u32>(EeIntc::stat_address) == 1u << EeIntc::timer0);
    CHECK((state.cop0[cop0::status] & cop0::status_exl) != 0);
}

TEST_CASE("INT0 reaches the EE a little after the request, and clearing it drops it at once") {
    Ps2 ps2 = make_ps2();

    ps2.bus.write<u32>(EeIntc::mask_address, 1u);
    ps2.intc.raise(0);
    // A PS2's core sees it a dozen or more cycles on, so a loop polling I_STAT reads it first.
    CHECK((ps2.ee.state().cop0[cop0::cause] & cop0::cause_ip2) == 0);
    ps2.machine.run_until(ps2.machine.latest_time() + EeInterruptDelay::int0_delay +
                          ticks_per_ee_cycle);
    CHECK((ps2.ee.state().cop0[cop0::cause] & cop0::cause_ip2) != 0);

    ps2.bus.write<u32>(EeIntc::stat_address, 1u);
    CHECK((ps2.ee.state().cop0[cop0::cause] & cop0::cause_ip2) == 0);
}
