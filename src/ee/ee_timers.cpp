#include "ee/ee_timers.h"

#include "common/bits.h"

#include <algorithm>

namespace {

constexpr u32 timer_stride = 0x800;
constexpr u32 count_register = 0x00;
constexpr u32 mode_register = 0x10;
constexpr u32 compare_register = 0x20;
constexpr u32 hold_register = 0x30;
constexpr u32 timers_with_hold = 2;

constexpr unsigned clock_high = 1;
constexpr unsigned clock_low = 0;
constexpr u32 mode_gate = 1u << 2;
constexpr u32 mode_zero_return = 1u << 6;
constexpr u32 mode_count_enable = 1u << 7;
constexpr u32 mode_compare_interrupt = 1u << 8;
constexpr u32 mode_overflow_interrupt = 1u << 9;
constexpr u32 mode_equal_flag = 1u << 10;
constexpr u32 mode_overflow_flag = 1u << 11;

constexpr u32 mode_flags = mode_equal_flag | mode_overflow_flag;
constexpr u32 mode_settings = 0x3FF;

constexpr u32 counter_mask = 0xFFFF;
constexpr u32 counter_range = 0x10000;

constexpr u32 clock_hblank = 3;

constexpr u32 mode_gate_vblank = 1u << 3;
constexpr unsigned gate_mode_high = 5;
constexpr unsigned gate_mode_low = 4;

constexpr u32 gate_while_low = 0;
constexpr u32 gate_reset_on_rise = 1;
constexpr u32 gate_reset_on_fall = 2;

Tick ticks_per_count(u32 mode) {
    switch (bits(mode, clock_high, clock_low)) {
    case 0: return ticks_per_bus_cycle;
    case 1: return ticks_per_bus_cycle * 16;
    default: return ticks_per_bus_cycle * 256;
    }
}

} // namespace

bool EeTimers::counts_by_time(const Timer& timer) const {
    return (timer.mode & mode_count_enable) != 0 && !timer.gate_paused &&
           bits(timer.mode, clock_high, clock_low) != clock_hblank;
}

void EeTimers::update_count(Timer& timer) {
    const Tick now = scheduler_.now();

    if (!counts_by_time(timer)) {
        timer.updated_at = now;
        return;
    }

    const Tick rate = ticks_per_count(timer.mode);
    const Tick counts = (now - timer.updated_at) / rate;

    timer.count += static_cast<u32>(counts);
    timer.updated_at += counts * rate;
}

EeTimers::EeTimers(Scheduler& scheduler)
    : scheduler_{scheduler}, boundary_event_{scheduler.register_event(
                                 "ee_timers.boundary", [this](u32 index) { on_event(index); })} {}

void EeTimers::schedule_next(u32 index) {
    Timer& timer = timers_[index];

    if (timer.event) {
        scheduler_.cancel(*timer.event);
        timer.event.reset();
    }
    if (!counts_by_time(timer)) {
        return;
    }

    const u32 count = timer.count & counter_mask;
    const u32 distance = (timer.compare - count) & counter_mask;
    const u32 to_compare = distance != 0 ? distance : counter_range;
    const u32 to_overflow = counter_range - count;
    const u32 counts = std::min(to_compare, to_overflow);

    timer.count = count;
    timer.event_is_compare = to_compare == counts;
    timer.event_is_overflow = to_overflow == counts;
    timer.event = scheduler_.schedule(timer.updated_at + counts * ticks_per_count(timer.mode),
                                      boundary_event_, index);
}

void EeTimers::reach_boundary(u32 index, bool compare, bool overflow) {
    Timer& timer = timers_[index];

    if (compare) {
        if ((timer.mode & mode_compare_interrupt) != 0) {
            raise_flag(index, mode_equal_flag);
        }
        if ((timer.mode & mode_zero_return) != 0) {
            timer.count = 0;
        }
    }
    if (overflow) {
        if ((timer.mode & mode_overflow_interrupt) != 0) {
            raise_flag(index, mode_overflow_flag);
        }
        timer.count &= counter_mask;
    }
}

void EeTimers::on_event(u32 index) {
    Timer& timer = timers_[index];

    timer.event.reset();
    update_count(timer);
    reach_boundary(index, timer.event_is_compare, timer.event_is_overflow);
    schedule_next(index);
}

void EeTimers::count_hblank(u32 index) {
    Timer& timer = timers_[index];

    ++timer.count;
    const bool overflow = timer.count >= counter_range;
    reach_boundary(index, (timer.count & counter_mask) == timer.compare, overflow);
}

void EeTimers::set_gate(Gate gate, bool high) {
    for (u32 index = 0; index < timers_.size(); ++index) {
        Timer& timer = timers_[index];
        const bool enabled = (timer.mode & mode_count_enable) != 0;
        const bool hblank_clock = bits(timer.mode, clock_high, clock_low) == clock_hblank;

        if (gate == Gate::HBlank && high && hblank_clock && enabled && !timer.gate_paused) {
            count_hblank(index);
        }

        const Gate selected =
            (timer.mode & mode_gate_vblank) != 0 || hblank_clock ? Gate::VBlank : Gate::HBlank;

        if (!enabled || (timer.mode & mode_gate) == 0 || selected != gate) {
            continue;
        }

        update_count(timer);

        const u32 gate_mode = bits(timer.mode, gate_mode_high, gate_mode_low);

        if (gate_mode == gate_while_low) {
            timer.gate_paused = high;
        } else if ((gate_mode == gate_reset_on_rise && high) ||
                   (gate_mode == gate_reset_on_fall && !high) ||
                   (gate_mode != gate_reset_on_rise && gate_mode != gate_reset_on_fall)) {
            timer.count = 0;
        }

        schedule_next(index);
    }
}

// Interrupts are edge-triggered, so a flag that's already set stays quiet.
void EeTimers::raise_flag(u32 index, u32 flag) {
    Timer& timer = timers_[index];

    if ((timer.mode & flag) == 0) {
        timer.mode |= flag;
        if (on_interrupt) {
            on_interrupt(index);
        }
    }
}

u64 EeTimers::next_change(u32 address) const {
    const u32 index = (address - base_address) / timer_stride;
    const u32 reg = (address - base_address) % timer_stride;
    const Timer& timer = timers_[index];
    if (reg != count_register || !counts_by_time(timer)) {
        return never;
    }
    // updated_at is a tick at or before now, from which the count runs on by the rate.
    const Tick rate = ticks_per_count(timer.mode);
    const Tick now = scheduler_.now();
    return timer.updated_at + ((now - timer.updated_at) / rate + 1) * rate;
}

u128 EeTimers::read(u32 address, unsigned) {
    const u32 index = (address - base_address) / timer_stride;
    const u32 reg = (address - base_address) % timer_stride;
    Timer& timer = timers_[index];

    u128 value{};

    switch (reg) {
    case count_register:
        update_count(timer);
        value.words[0] = timer.count & counter_mask;
        break;
    case mode_register: value.words[0] = timer.mode; break;
    case compare_register: value.words[0] = timer.compare; break;
    case hold_register:
        if (index < timers_with_hold) {
            value.words[0] = timer.hold;
            break;
        }
        [[fallthrough]];
    default:
        if (warned_(address)) {
            logging::warn("timers", "unknown register read at {:#010x}", address);
        }
        break;
    }
    return value;
}

void EeTimers::write(u32 address, unsigned, u128 value) {
    const u32 index = (address - base_address) / timer_stride;
    const u32 reg = (address - base_address) % timer_stride;
    const u32 written = value.words[0];
    Timer& timer = timers_[index];

    update_count(timer);

    switch (reg) {
    case count_register:
        timer.count = written & counter_mask;
        timer.updated_at = scheduler_.now();
        break;
    case mode_register:
        timer.count &= counter_mask;
        timer.mode = (written & mode_settings) | (timer.mode & mode_flags & ~written);
        if ((timer.mode & mode_gate) == 0) {
            timer.gate_paused = false;
        }
        break;
    case compare_register: timer.compare = written & counter_mask; break;
    case hold_register:
        if (index < timers_with_hold) {
            timer.hold = written & counter_mask;
            break;
        }
        [[fallthrough]];
    default:
        if (warned_(address)) {
            logging::warn("timers", "unknown register write at {:#010x}", address);
        }
        return;
    }

    schedule_next(index);
}
