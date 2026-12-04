#pragma once

#include "common/log.h"
#include "common/state_archive.h"
#include "common/types.h"
#include "sim/port.h"
#include "sim/scheduler.h"
#include "vu/vector_unit.h"
#include "vu/vu_arithmetic.h"
#include "vu/vu_hazards.h"
#include "vu/vu_lower.h"

#include <array>
#include <deque>
#include <functional>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

class VuCore;
class VuJit;
struct VuAccess;

// What compiled microprograms call: each does one part of a pair as VuCore::step() would.
struct VuJitCalls {
    // A lower instruction, with `next_pc` where step() would have moved PC to, with the
    // division unit's and the EFU's latency and the flags' delay, as step() runs it.
    static void lower(VuCore* core, u32 raw, u32 op, u32 next_pc); // `op` a VuLowerOp
    // The start of a pair whose cycle has reached `settle_at`: Q or P lands.
    static void settle(VuCore* core);
    // WAITQ and WAITP, and DIV, SQRT or RSQRT, decoded as `op`, as run_lower() does them.
    static void wait_q(VuCore* core);
    static void wait_p(VuCore* core);
    static void divide(VuCore* core, const VuUpperOp* op, u32 latency);
    static void upper(VuCore* core, const VuUpperOp* op);
    // The end of a pair: a lower instruction's float result lands, unless the upper one wrote
    // `upper_destination` and it's the same register.
    static void finish(VuCore* core, u32 upper_destination);
    static u32 upper_destination(u32 upper);
    // VU0's accesses to VU1's registers, through its data, as the interpreter makes them: a
    // quadword's lanes into `into`, or VF[fs]'s or VI[it]'s into the lanes DEST picks.
    static void read_window(VuCore* core, u32 quadword, u32* into);
    static void write_window_vector(VuCore* core, u32 quadword, u32 dest, u32 fs);
    static void write_window_integer(VuCore* core, u32 quadword, u32 dest, u32 it);
    // Before a store to data memory while a kick is still reading its packet: PATH1 reads what's
    // due before the store's cycle.
    static void read_kick(VuCore* core);
};

// Runs one vector unit's microprograms. Each instruction pair takes one EE cycle. Most results are
// ready at once, but Q and P land as many cycles after their division or EFU instruction as the
// hardware takes, since software pipelines its divisions around that: until then, reads see the
// old value. Other stalls aren't modelled, so a program that relies on them still works.
class VuCore {
public:
    void serialize(StateArchive& archive) {
        archive(running_, ending_, stop_after_next_, branch_pending_, pc_, branch_target_, top_,
                itop_, deferred_register_, deferred_value_, kick_active_, kick_last_packet_,
                kick_address_, kick_quadwords_left_, kick_reading_, kick_by_time_, kick_due_,
                kick_read_, kick_unsent_, event_, q_pending_, q_pending_value_, q_ready_at_,
                p_pending_, p_pending_value_, p_ready_at_, flags_at_start_);
        if (archive.loading()) {
            update_settle_at();
            watch_for_room(); // It may be waiting for some
        }
    }

    VuCore(Scheduler& scheduler, VectorUnits& units, u32 index);
    ~VuCore();

    // Starts at a byte address in micro memory. Starting a running unit is ignored.
    // Starts a program `delay` from now, as an MSCAL does three cycles after the VIF takes it.
    void start(u32 address, Tick delay = ticks_per_ee_cycle);
    void resume(Tick delay = ticks_per_ee_cycle);

    // Runs the microprogram to its end at once, as the EE waits for VU0 at an interlocking
    // instruction, rather than in bursts as time passes.
    void finish();

    bool running() const { return running_; }

    // Before writing its memory at `time`, a VIF runs the program up to then.
    void catch_up(Tick time);

    // When, from `time` on, its VIF can write its memory: not in a cycle the program loads or
    // stores in. Runs the program up to the cycle before.
    Tick write_time(Tick time);

    // When its VIF next writes, which a burst doesn't run past, if the VIF is busy.
    std::function<std::optional<Tick>()> next_write;

    // Runs microprograms compiled, where they can be, rather than a pair at a time.
    void use_jit(bool use);

    // How finely it runs (docs/granularity.md): the most cycles a burst runs, and the most
    // quadwords PATH1 hands the GIF an event.
    // For the realtime machine (granularity.md, C7): what an XGKICK sends goes straight to the
    // GIF as it's read, read whole at the XGKICK, while this takes it; once it doesn't, the rest
    // goes through gif_output as before. Empty, nothing does.
    std::function<bool(const u128&)> kick_directly;
    // Then told it's been given all it will be at that time.
    std::function<void()> kicked_directly;

    void set_granularity(u32 burst_cycles, u32 kick_quadwords) {
        burst_cycles_ = burst_cycles;
        burst_kick_quadwords_ = kick_quadwords;
    }

    // For a span of its VIF's: see vu_core.cpp.
    std::optional<Tick> start_whole(u32 address, Tick at);
    bool can_start_whole() const { return !running_ && !event_ && !kick_active_ && !held_end_; }
    u32 resume_address() const;
    std::optional<Tick> held_end() const { return held_end_; }
    void end_held();
    void schedule_held_end();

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
    u32 burst_cycles_ = 128;
    u32 burst_kick_quadwords_ = 8;
    friend struct VuJitCalls;
    static constexpr u32 no_register = 32;

    void schedule(Tick delay);
    void schedule_at(Tick time);
    void begin_program(u32 address);
    bool run_burst(Tick at, u32 limit);
    bool holding_ends_ = false;
    std::optional<Tick> held_end_; // Only within a span, so not saved
    void watch_for_room();
    void run();
    void hold_end(bool ended);
    std::pair<u32, bool> run_cycles(u32 limit);
    bool step();
    void execute_lower(VuLowerOp op, u32 raw);
    void execute_efu(VuLowerOp op, u32 raw);
    void pump_kick();
    void begin_kick(u32 address);
    void read_kick(u64 before);
    u128 read_kick_quadword();
    void read_kick_now();
    void kick_by_time(Tick now);
    // When VU1's cycle `cycle` is, by the burst it's in.
    Tick tick_of(u64 cycle) const {
        return burst_tick_ + (cycle - burst_cycle_) * ticks_per_ee_cycle;
    }
    void catch_up_program(Tick time);

    u128 read_quadword(u32 address);
    u32 read_data(u32 address, u32 lane);
    void write_data(u32 address, u32 lane, u32 value);
    u32 read_code(u32 address) const;

    void defer_float(u32 reg, u32 dest, const VuVector& source);
    void settle_results();
    using Flags = VuRegisters::FlagSnapshot;
    Flags visible_flags() const;
    void record_flags();
    void waited_from(u64 before);
    void wait_for_operands(const VuAccess& access);
    void note_results(const VuAccess& access);
    void land_q();
    void land_p();
    void update_settle_at();
    void run_lower(VuLowerOp op, u32 lower);
    void jump(u32 target);

    u32 code_bytes() const { return static_cast<u32>(unit_.code().size()); }

    // Each pair as decoded, for as long as its words stay the same: both instructions, and the
    // registers the pair reads and writes, as the hazards see them. Nothing needs to know when
    // micro memory changes, since a changed word decodes again.
    struct DecodedPair {
        u32 lower = 0;
        u32 upper = 0;
        VuLowerOp lower_op = VuLowerOp::Unknown;
        VuUpperOp op;
        VuAccess access;
        bool valid = false;
    };
    std::vector<DecodedPair> decoded_;

    Scheduler& scheduler_;
    EventType run_event_;
    VectorUnits& units_;
    VectorUnit& unit_;
    u32 index_;
    bool running_ = false;
    // Its program has run its last pair, in a burst that ends later; it reads as running until
    // the event at that end, as on a PS2 (vpu-stat-probe's vcallms).
    bool ending_ = false;
    bool stop_after_next_ = false;
    bool branch_pending_ = false;
    u32 pc_ = 0;
    u32 branch_target_ = 0;
    u32 top_ = 0;
    u32 itop_ = 0;

    // A lower instruction's float result lands after the upper one, which sees the old value.
    u32 deferred_register_ = no_register;
    VuVector deferred_value_{};

    // Q and P still on their way, by the cycle count in the registers.
    bool q_pending_ = false;
    u32 q_pending_value_ = 0;
    u64 q_ready_at_ = 0;
    bool p_pending_ = false;
    u32 p_pending_value_ = 0;
    u64 p_ready_at_ = 0;
    // The earlier of the two, or never, which compiled code compares the cycle count with.
    u64 settle_at_ = ~u64{0};

    // The flags as a program found them, for tests in its first four cycles.
    Flags flags_at_start_{};

    bool kick_active_ = false;
    bool kick_last_packet_ = false;
    u32 kick_address_ = 0;
    u32 kick_quadwords_left_ = 0;
    // PATH1 reads the packet as it goes, a quadword every three cycles from the XGKICK's, the
    // tag first, as a PS2 does (vu-hardware.md, "XGKICK's pace"), whether VU1 runs or not, as a
    // packet may go on into what its next program writes: each writer to data memory lets it
    // read what's due before the write first. It goes by VU1's cycles while the program runs,
    // so that whatever runs it reads the same, and by time once VU1 stops or waits on a second
    // XGKICK, when its cycles stop. What it's read waits here to go to the GIF, which takes it at
    // the pace it did before.
    bool kick_reading_ = false;
    bool kick_by_time_ = false;
    u64 kick_due_ = 0;  // When the next quadword is read: VU1's cycle, or the time
    u32 kick_read_ = 0; // Quadwords read so far
    std::deque<u128> kick_unsent_;
    // Where the current burst began, in time and in VU1's cycles, which tick_of() counts from.
    Tick burst_tick_ = 0;
    u64 burst_cycle_ = 0;

    std::optional<EventId> event_;
    bool watching_for_room_ = false;
    std::unique_ptr<VuJit> jit_;
    logging::FirstSeen warned_;
};
