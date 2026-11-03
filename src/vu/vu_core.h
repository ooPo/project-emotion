#pragma once

#include "common/log.h"
#include "common/state_archive.h"
#include "common/types.h"
#include "sim/port.h"
#include "sim/scheduler.h"
#include "vu/vector_unit.h"
#include "vu/vu_arithmetic.h"

#include <functional>
#include <optional>
#include <vector>

// Runs one vector unit's microprograms. Each instruction pair takes one EE cycle and its results
// are ready at once, so there's no pipeline yet: a program that relies on stalls works, and one
// that relies on reading a stale register doesn't.
class VuCore {
public:
    void serialize(StateArchive& archive) {
        archive(running_, stop_after_next_, branch_pending_, pc_, branch_target_, top_, itop_,
                deferred_register_, deferred_value_, kick_active_, kick_last_packet_, kick_address_,
                kick_quadwords_left_, event_);
    }

    VuCore(Scheduler& scheduler, VectorUnits& units, u32 index);

    // Starts at a byte address in micro memory. Starting a running unit is ignored.
    void start(u32 address);
    void resume();

    bool running() const { return running_; }

    // Whether PATH1 still has data to send from an XGKICK.
    bool kicking() const { return kick_active_; }

    void set_tops(u32 top, u32 itop) {
        top_ = top;
        itop_ = itop;
    }

    Output<u128> gif_output; // PATH1, on VU1 only

    // Called when the unit has stopped and its last XGKICK has gone.
    std::function<void()> on_idle;

private:
    static constexpr u32 no_register = 32;

    void schedule(Tick delay);
    void run();
    bool step();
    void execute_lower(u32 raw);
    void execute_efu(u32 raw);
    bool execute_special(u32 raw);
    void pump_kick();
    void begin_kick(u32 address);

    u128 read_quadword(u32 address);
    u32 read_data(u32 address, u32 lane);
    void write_data(u32 address, u32 lane, u32 value);
    u32 read_code(u32 address) const;

    void defer_float(u32 reg, u32 dest, const VuVector& source);
    void jump(u32 target);

    u32 code_bytes() const { return static_cast<u32>(unit_.code().size()); }

    // Upper instructions as decoded, by pair, for as long as each word stays the same. Nothing
    // needs to know when micro memory changes, since a changed word decodes again.
    struct DecodedUpper {
        u32 raw = 0;
        VuUpperOp op;
        bool valid = false;
    };
    std::vector<DecodedUpper> decoded_upper_;

    Scheduler& scheduler_;
    EventType run_event_;
    VectorUnits& units_;
    VectorUnit& unit_;
    u32 index_;
    bool running_ = false;
    bool stop_after_next_ = false;
    bool branch_pending_ = false;
    u32 pc_ = 0;
    u32 branch_target_ = 0;
    u32 top_ = 0;
    u32 itop_ = 0;

    // A lower instruction's float result lands after the upper one, which sees the old value.
    u32 deferred_register_ = no_register;
    VuVector deferred_value_{};

    bool kick_active_ = false;
    bool kick_last_packet_ = false;
    u32 kick_address_ = 0;
    u32 kick_quadwords_left_ = 0;

    std::optional<EventId> event_;
    logging::FirstSeen warned_;
};
