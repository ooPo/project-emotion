#pragma once

#include "bus/bus.h"
#include "common/state_archive.h"
#include "common/types.h"
#include "gs/display.h"
#include "sim/scheduler.h"

#include <functional>
#include <string>

// The video signal's timing: lines, fields and blanks, worked out from the sync registers and
// guest time alone. The GS keeps one to show its picture, and the EE's side keeps another for
// its blanks. The two run exactly in step, so the blanks need no messages from the GS, which
// would reach the EE a lookahead late.
class GsVideoClock {
public:
    void serialize(StateArchive& archive) { archive(timing_, line_, odd_field_); }

    // `registers` are the privileged registers it reads the timing from at the start of each
    // field. Its events take `name` as their prefix.
    GsVideoClock(Scheduler& scheduler, const std::string& name,
                 const GsPrivilegedRegisters& registers);

    // At the start of each line, with where the beam is, before the blanks move on.
    std::function<void(const GsBeam&)> on_line;
    std::function<void(bool high)> on_hblank;
    std::function<void(bool high)> on_vblank;

    bool odd_field() const { return odd_field_; }

private:
    void begin_line();

    Scheduler& scheduler_;
    const GsPrivilegedRegisters& registers_;
    EventType begin_line_event_;
    EventType end_hblank_event_;
    GsVideoTiming timing_{};
    u32 line_ = 0;
    bool odd_field_ = false;
};

// The blanks, as the EE and IOP see them, from a video clock in the EE's domain. It stands
// between the EE's bus and the GS, keeping a copy of the privileged registers as the EE writes
// them, which is the only way they change.
//
// The GS's own interrupts for the blanks, HSINT and VSINT, come from here too, since they also
// follow the beam: the CSR's flags for them, as IMR masks them, raise `on_interrupt`. The GS must
// then leave them out of its own interrupt, which keeps SIGNAL, FINISH and the rest.
class GsBlanks : public IoDevice {
public:
    void serialize(StateArchive& archive) {
        archive(registers_, flags_, imr_, line_);
        clock_.serialize(archive);
    }

    // `gs` is the GS as the EE's bus reaches it.
    GsBlanks(Scheduler& scheduler, IoDevice& gs);

    u128 read(u32 address, unsigned bytes) override { return gs_.read(address, bytes); }
    void write(u32 address, unsigned bytes, u128 value) override;

    std::function<void(bool high)> on_hblank;
    std::function<void(bool high)> on_vblank;
    std::function<void()> on_interrupt;

private:
    void raise(u64 flag);
    void update_interrupt();

    IoDevice& gs_;
    GsPrivilegedRegisters registers_{};
    u64 flags_ = 0; // The CSR's HSINT and VSINT
    u64 imr_ = 0;
    bool line_ = false;
    GsVideoClock clock_;
};
