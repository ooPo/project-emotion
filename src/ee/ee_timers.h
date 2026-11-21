#pragma once

#include "bus/bus.h"
#include "common/log.h"
#include "common/state_archive.h"
#include "common/types.h"
#include "sim/scheduler.h"

#include <array>
#include <functional>
#include <optional>

// The four EE timers. A counter isn't stepped: its value comes from the time since it was last
// updated, and an event is scheduled only for the next compare or overflow.
//
// H-blank clocking and gating come from the GS's signals. The gate edges follow the manual, but
// how a gated timer behaves between edges needs confirming on hardware.
class EeTimers : public IoDevice {
public:
    void serialize(StateArchive& archive) { archive(timers_); }

    static constexpr u32 base_address = 0x10000000;
    static constexpr u32 mapped_size = 0x2000;

    enum class Gate { HBlank, VBlank };

    explicit EeTimers(Scheduler& scheduler);

    // Reports a level change on a gate signal.
    void set_gate(Gate gate, bool high);

    u128 read(u32 address, unsigned bytes) override;
    // A COUNT counting by time changes at its next tick; one counting H-blanks only at an event.
    u64 next_change(u32 address) const override;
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
        bool gate_paused = false;
    };

    void update_count(Timer& timer);
    void schedule_next(u32 index);
    void on_event(u32 index);
    void raise_flag(u32 index, u32 flag);
    void count_hblank(u32 index);
    void reach_boundary(u32 index, bool compare, bool overflow);
    bool counts_by_time(const Timer& timer) const;

    Scheduler& scheduler_;
    EventType boundary_event_;
    std::array<Timer, 4> timers_;
    logging::FirstSeen warned_;
};
