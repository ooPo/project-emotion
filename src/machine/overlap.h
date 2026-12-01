#pragma once

#include "common/types.h"
#include "ee/ee_dmac.h"
#include "gs/gs.h"
#include "gs/video_clock.h"
#include "sim/scheduler.h"
#include "vif/vif.h"

#include <functional>
#include <limits>

// The realtime machine's overlap (docs/overlap.md): a list sent on channel 1 flies, the graphics
// side and the GS working through it while the EE goes on to the next frame's work.
//
// A game that sends a frame's list and waits for it takes turns with the graphics side. It
// doesn't need the list done, only to be told when it was, and that's told by rule: the list's
// end as long after its start as the last list's came, and the GS's FINISH likewise. For that
// long the graphics side and the GS send the EE nothing, so they're quiet towards it and don't
// hold it back. The two sides join at each list's start, where what the last list did is read,
// and wherever the EE reads or writes the graphics side, which waits for it as ever.
//
// A list flies only if the one before it was seen whole and sent the EE nothing but what the
// rule can tell: no interrupt of VIF1's, no SIGNAL, one FINISH or none. And only if the last
// two lists were long, and as long as each other to a sixteenth: a game that sends a frame as
// one list, as Shadow of the Colossus and Katamari Damacy do, and not one that sends several
// of all lengths, as Final Fantasy X does, whose ends the rule would tell far too late. What a
// flight gives up is that its signals come when the last list's did.
class Overlap : public EeDmac::ListFlight {
public:
    static constexpr Tick never = std::numeric_limits<Tick>::max();
    // The shortest list worth flying: four of the realtime machine's lookaheads.
    static constexpr Tick least_length = 65'536 * ticks_per_ee_cycle;

    struct Machine {
        // Runs an action with the graphics side standing at the EE's time, and one with the GS.
        std::function<void(const std::function<void()>&)> with_graphics;
        std::function<void(const std::function<void()>&)> with_gs;
        // Flies or lands the channels to the graphics side: see MachineBuilder::ChannelFlight.
        std::function<void(bool)> fly_channels;
        // How many times those channels' readers have told their writers anything.
        std::function<u64()> channels_told;
        // The graphics side quiet by rule, and what it has sent the EE.
        std::function<void(bool)> quiet_graphics;
        std::function<u64()> graphics_sent;
        std::function<u64()> graphics_late;
    };

    Overlap(Machine machine, Vif& vif1, Gs& gs, GsBlanks& blanks)
        : machine_{std::move(machine)}, vif1_{vif1}, gs_{gs}, blanks_{blanks} {}

    void begin(Tick now) override;
    bool flying() const override { return flying_; }
    Tick end() const override { return started_ + length_; }
    Tick due() const override { return finish_due_; }
    void run(Tick now) override;
    void land() override;

    struct Counts {
        u64 lists = 0;
        u64 flown = 0;
        u64 landed_early = 0;    // By a full channel or a write the EE's side can't answer
        u64 finishes_told = 0;   // FINISH told by rule
        u64 finishes_untold = 0; // The GS raised one in flight that the rule hadn't told
        u64 finishes_early = 0;  // Told by rule before the GS's own, which is then dropped
        u64 late = 0;            // What the graphics side sent the EE in flight after all
    };
    Counts counts() const;

private:
    void land_graphics();
    void land_gs();

    Machine machine_;
    Vif& vif1_;
    Gs& gs_;
    GsBlanks& blanks_;
    Counts counts_;
    bool flying_ = false;
    bool told_finish_ = false;
    Tick started_ = 0;        // When the list under way, or the last, began; 0 before the first
    Tick length_ = 0;         // The last list's, from its start to VIF1 running dry
    Tick finish_after_ = 0;   // How long after its start the last list's FINISH came, or 0
    Tick finish_due_ = never; // When this flight's is to be told
    u64 graphics_sent_ = 0;   // As they stood at the last list's start
    u64 finishes_ = 0;
};
