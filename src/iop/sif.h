#pragma once

#include "bus/bus.h"
#include "common/log.h"
#include "common/state_archive.h"
#include "common/types.h"
#include "sim/scheduler.h"

#include <cstddef>
#include <vector>

// The registers the EE and IOP use to signal each other. Each CPU sees them at its own address,
// and each flag register is set by one side and cleared by the other.
//
// With the IOP in a domain of its own, each side has a copy. A copy changes at once for its own
// side's writes and keeps a journal of them, stamped with the time. At each boundary, both copies
// start again from the last boundary's registers and replay both journals in time order, the
// EE's first at the same time, so they always agree.
class Sif {
public:
    Sif() = default;
    explicit Sif(Scheduler& scheduler) : scheduler_{&scheduler} {}

    void serialize(StateArchive& archive) {
        if (!journal_.empty()) {
            throw StateError{"SIF writes are still waiting for a boundary"};
        }
        archive(registers_, at_boundary_);
    }

    static constexpr u32 ee_base = 0x1000F200;
    static constexpr u32 ee_end = 0x1000F270;
    static constexpr u32 iop_base = 0x1D000000;

    // Each direction of SIF DMA goes through a FIFO of this many quadwords.
    static constexpr std::size_t fifo_capacity = 8;

    u32 read(u32 offset) const;
    void write_from_ee(u32 offset, u32 value);
    void write_from_iop(u32 offset, u32 value);

    void keep_journal() { journaling_ = true; }
    static void reconcile(Sif& ee_copy, Sif& iop_copy);

private:
    struct Registers {
        u32 ms_com = 0;
        u32 sm_com = 0;
        u32 ms_flag = 0;
        u32 sm_flag = 0;
        u32 control = 0;
    };

    struct Write {
        bool from_ee;
        u32 offset;
        u32 value;
        Tick time = 0;
    };

    static void apply(Registers& registers, const Write& write);
    void record(Write write);

    Scheduler* scheduler_ = nullptr;
    Registers registers_;
    Registers at_boundary_;
    std::vector<Write> journal_;
    bool journaling_ = false;
};

// The IOP's view, as a device on its bus.
class SifIopPort : public IoDevice {
public:
    explicit SifIopPort(Sif& sif) : sif_{sif} {}

    u128 read(u32 address, unsigned bytes) override;
    void write(u32 address, unsigned bytes, u128 value) override;

private:
    Sif& sif_;
};
