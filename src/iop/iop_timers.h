#pragma once

#include "common/state_archive.h"
#include "common/types.h"
#include "sim/scheduler.h"

#include <array>
#include <functional>
#include <optional>

// The IOP's six timers: three of 16 bits inherited from the PS1, and three new ones of 32 bits.
// Gates aren't modelled yet.
class IopTimers {
public:
    void serialize(StateArchive& archive) { archive(timers_); }

    static constexpr u32 timer_count = 6;

    explicit IopTimers(Scheduler& scheduler);

    static bool contains(u32 address);
    u32 read(u32 address);
    void write(u32 address, u32 value);

    // Counts one line for the timers that are clocked by HBLANK.
    void hblank();

    std::function<void(u32 timer)> on_interrupt;

private:
    struct Timer {
        u64 count = 0;
        u32 mode = 0;
        u64 target = 0;
        Tick updated_at = 0;
        bool event_is_compare = false;
        bool event_is_overflow = false;
        std::optional<EventId> event;
    };

    bool counts_by_time(u32 index) const;
    bool counts_lines(u32 index) const;
    Tick ticks_per_count(u32 index) const;
    u64 range(u32 index) const;
    void update_count(u32 index);
    void schedule_next(u32 index);
    void on_event(u32 index);
    void reach_boundary(u32 index, bool compare, bool overflow);
    void raise_flag(u32 index, u32 flag);

    Scheduler& scheduler_;
    EventType boundary_event_;
    std::array<Timer, timer_count> timers_;
};
