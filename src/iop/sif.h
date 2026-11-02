#pragma once

#include "bus/bus.h"
#include "common/log.h"
#include "common/state_archive.h"
#include "common/types.h"

#include <cstddef>

// The registers the EE and IOP use to signal each other. Each CPU sees them at its own address,
// and each flag register is set by one side and cleared by the other.
class Sif {
public:
    void serialize(StateArchive& archive) {
        archive(ms_com_, sm_com_, ms_flag_, sm_flag_, control_);
    }

    static constexpr u32 ee_base = 0x1000F200;
    static constexpr u32 ee_end = 0x1000F270;
    static constexpr u32 iop_base = 0x1D000000;

    // Each direction of SIF DMA goes through a FIFO of this many quadwords.
    static constexpr std::size_t fifo_capacity = 8;

    u32 read(u32 offset) const;
    void write_from_ee(u32 offset, u32 value);
    void write_from_iop(u32 offset, u32 value);

private:
    u32 ms_com_ = 0;
    u32 sm_com_ = 0;
    u32 ms_flag_ = 0;
    u32 sm_flag_ = 0;
    u32 control_ = 0;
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
