#include "iop/iop_timers.h"

#include "common/bits.h"

#include <algorithm>

namespace {

constexpr u32 legacy_base = 0x1F801100;
constexpr u32 legacy_end = 0x1F801130;
constexpr u32 new_base = 0x1F801480;
constexpr u32 new_end = 0x1F8014B0;
constexpr u32 timer_stride = 0x10;
constexpr u32 legacy_timers = 3;

constexpr u32 count_register = 0x0;
constexpr u32 mode_register = 0x4;
constexpr u32 target_register = 0x8;

constexpr u32 mode_zero_return = 1u << 3;
constexpr u32 mode_compare_interrupt = 1u << 4;
constexpr u32 mode_overflow_interrupt = 1u << 5;
constexpr u32 mode_repeat = 1u << 6;
constexpr u32 mode_toggle = 1u << 7;
constexpr u32 mode_external = 1u << 8;
constexpr u32 mode_timer2_prescale = 1u << 9;
constexpr u32 mode_interrupt_ready = 1u << 10;
constexpr u32 mode_compare_flag = 1u << 11;
constexpr u32 mode_overflow_flag = 1u << 12;

constexpr unsigned prescale_high = 14;
constexpr unsigned prescale_low = 13;

constexpr u32 mode_flags = mode_compare_flag | mode_overflow_flag;

// The pixel clock is 13.5 MHz in every screen mode, rounded here to a whole number of ticks.
constexpr Tick ticks_per_pixel = 349;

u32 index_of(u32 address) {
    return address < legacy_end ? (address - legacy_base) / timer_stride
                                : legacy_timers + (address - new_base) / timer_stride;
}

} // namespace

bool IopTimers::contains(u32 address) {
    return (address >= legacy_base && address < legacy_end) ||
           (address >= new_base && address < new_end);
}

bool IopTimers::counts_lines(u32 index) const {
    return (index == 1 || index == 3) && (timers_[index].mode & mode_external) != 0;
}

bool IopTimers::counts_by_time(u32 index) const {
    return !counts_lines(index);
}

Tick IopTimers::ticks_per_count(u32 index) const {
    const u32 mode = timers_[index].mode;

    if (index == 0 && (mode & mode_external) != 0) {
        return ticks_per_pixel;
    }
    if (index == 2 && (mode & mode_timer2_prescale) != 0) {
        return ticks_per_iop_cycle * 8;
    }
    if (index >= 4) {
        switch (bits(mode, prescale_high, prescale_low)) {
        case 1: return ticks_per_iop_cycle * 8;
        case 2: return ticks_per_iop_cycle * 16;
        case 3: return ticks_per_iop_cycle * 256;
        default: break;
        }
    }
    return ticks_per_iop_cycle;
}

u64 IopTimers::range(u32 index) const {
    return index < legacy_timers ? u64{1} << 16 : u64{1} << 32;
}

void IopTimers::update_count(u32 index) {
    Timer& timer = timers_[index];
    const Tick now = scheduler_.now();

    if (!counts_by_time(index)) {
        timer.updated_at = now;
        return;
    }

    const Tick rate = ticks_per_count(index);
    const Tick counts = (now - timer.updated_at) / rate;

    timer.count += counts;
    timer.updated_at += counts * rate;
}

IopTimers::IopTimers(Scheduler& scheduler)
    : scheduler_{scheduler}, boundary_event_{scheduler.register_event(
                                 "iop_timers.boundary", [this](u32 index) { on_event(index); })} {}

void IopTimers::schedule_next(u32 index) {
    Timer& timer = timers_[index];

    if (timer.event) {
        scheduler_.cancel(*timer.event);
        timer.event.reset();
    }
    if (!counts_by_time(index)) {
        return;
    }

    const u64 size = range(index);
    const u64 count = timer.count & (size - 1);
    const u64 distance = (timer.target - count) & (size - 1);
    const u64 to_compare = distance != 0 ? distance : size;
    const u64 to_overflow = size - count;
    const u64 counts = std::min(to_compare, to_overflow);

    timer.count = count;
    timer.event_is_compare = to_compare == counts;
    timer.event_is_overflow = to_overflow == counts;
    timer.event = scheduler_.schedule(timer.updated_at + counts * ticks_per_count(index),
                                      boundary_event_, index);
}

void IopTimers::raise_flag(u32 index, u32 flag) {
    Timer& timer = timers_[index];
    const bool ready = (timer.mode & mode_interrupt_ready) != 0;

    timer.mode |= flag;

    if ((timer.mode & mode_repeat) == 0) {
        timer.mode &= ~mode_interrupt_ready;
    } else if ((timer.mode & mode_toggle) != 0) {
        timer.mode ^= mode_interrupt_ready;
    }
    if (ready && on_interrupt) {
        on_interrupt(index);
    }
}

void IopTimers::reach_boundary(u32 index, bool compare, bool overflow) {
    Timer& timer = timers_[index];

    if (compare) {
        if ((timer.mode & mode_compare_interrupt) != 0) {
            raise_flag(index, mode_compare_flag);
        }
        if ((timer.mode & mode_zero_return) != 0) {
            timer.count = 0;
        }
    }
    if (overflow) {
        if ((timer.mode & mode_overflow_interrupt) != 0) {
            raise_flag(index, mode_overflow_flag);
        }
        timer.count &= range(index) - 1;
    }
}

void IopTimers::on_event(u32 index) {
    Timer& timer = timers_[index];

    timer.event.reset();
    update_count(index);
    reach_boundary(index, timer.event_is_compare, timer.event_is_overflow);
    schedule_next(index);
}

void IopTimers::hblank() {
    for (u32 index = 0; index < timer_count; ++index) {
        if (!counts_lines(index)) {
            continue;
        }

        Timer& timer = timers_[index];
        const u64 size = range(index);

        timer.count = (timer.count + 1) & (size - 1);
        reach_boundary(index, timer.count == (timer.target & (size - 1)), timer.count == 0);
    }
}

u32 IopTimers::read(u32 address) {
    const u32 index = index_of(address);
    Timer& timer = timers_[index];

    switch (address & (timer_stride - 1)) {
    case count_register:
        update_count(index);
        return static_cast<u32>(timer.count & (range(index) - 1));
    case mode_register: {
        const u32 mode = timer.mode;
        timer.mode &= ~mode_flags;
        return mode;
    }
    case target_register: return static_cast<u32>(timer.target);
    default: return 0;
    }
}

void IopTimers::write(u32 address, u32 value) {
    const u32 index = index_of(address);
    Timer& timer = timers_[index];

    update_count(index);

    switch (address & (timer_stride - 1)) {
    case count_register: timer.count = value & (range(index) - 1); break;
    case mode_register:
        timer.mode = (value & ~mode_flags) | mode_interrupt_ready;
        timer.count = 0;
        timer.updated_at = scheduler_.now();
        break;
    case target_register:
        timer.target = value & (range(index) - 1);
        if ((timer.mode & mode_toggle) == 0) {
            timer.mode |= mode_interrupt_ready;
        }
        break;
    default: return;
    }
    schedule_next(index);
}
