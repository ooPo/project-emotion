#pragma once

#include "common/state_archive.h"
#include "common/types.h"
#include "sim/scheduler.h"

#include <functional>
#include <optional>

// The way from an interrupt controller to the EE's core, which takes time on a PS2: a request
// reaches the core some cycles after it latches, so a loop polling I_STAT reads it before the
// exception. Measured from unmasking a pending request with a write to I_MASK: 12 to 74 cycles to
// the exception (tests/hardware/ee_probe.c, docs/discoveries.md). The line rises after the
// shortest of those, and falls at once.
class EeInterruptDelay {
public:
    void serialize(StateArchive& archive) { archive(wanted_, line_, event_); }

    static constexpr Tick delay = 12 * ticks_per_ee_cycle;

    EeInterruptDelay(Scheduler& scheduler, std::string name)
        : scheduler_{scheduler},
          event_type_{scheduler.register_event(std::move(name), [this](u32) { rise(); })} {}

    // The controller's line, as it changes; the core's follows.
    void set(bool asserted) {
        wanted_ = asserted;
        if (!asserted) {
            if (event_) {
                scheduler_.cancel(*event_);
                event_.reset();
            }
            if (line_) {
                line_ = false;
                on_line(false);
            }
            return;
        }
        if (!line_ && !event_) {
            event_ = scheduler_.schedule(scheduler_.now() + delay, event_type_);
        }
    }

    std::function<void(bool)> on_line;

private:
    void rise() {
        event_.reset();
        if (wanted_ && !line_) {
            line_ = true;
            on_line(true);
        }
    }

    Scheduler& scheduler_;
    EventType event_type_;
    bool wanted_ = false;
    bool line_ = false;
    std::optional<EventId> event_;
};
