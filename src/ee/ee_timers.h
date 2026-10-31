#pragma once

#include "bus/bus.h"
#include "common/log.h"
#include "common/types.h"
#include "sim/scheduler.h"

#include <array>
#include <functional>
#include <optional>

// The four EE timers. A counter isn't stepped: its value comes from the time since it was last
// updated, and an event is scheduled only for the next compare or overflow.
//
// Gating needs H-blank and V-blank, which don't exist yet, so a gated timer counts freely.
class EeTimers : public IoDevice {
public:
    static constexpr u32 base_address = 0x10000000;
    static constexpr u32 mapped_size = 0x2000;

    explicit EeTimers(Scheduler& scheduler) : scheduler_{scheduler} {}

    u128 read(u32 address, unsigned bytes) override;
    void write(u32 address, unsigned bytes, u128 value) override;

    // Called with the timer's number when its interrupt flags rise.
    std::function<void(u32)> on_interrupt;

private:
    struct Timer {
        u32 count = 0;
        u32 mode = 0;
        u32 compare = 0;
        u32 hold = 0;
        Tick updated_at = 0;
        std::optional<EventId> event;
        bool event_is_compare = false;
        bool event_is_overflow = false;
    };

    void update_count(Timer& timer);
    void schedule_next(u32 index);
    void on_event(u32 index);
    void raise_flag(u32 index, u32 flag);

    Scheduler& scheduler_;
    std::array<Timer, 4> timers_;
    logging::FirstSeen warned_;
};
