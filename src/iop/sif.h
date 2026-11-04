#pragma once

#include "bus/bus.h"
#include "common/log.h"
#include "common/state_archive.h"
#include "common/types.h"

#include <cstddef>

// The registers the EE and IOP use to signal each other. Each CPU sees them at its own address,
// and each flag register is set by one side and cleared by the other.
//
// There is one copy, on the IOP's side. With the IOP in a domain of its own, the EE reaches it as
// it reaches any device there, waiting until the IOP stands at the EE's time.
class Sif {
public:
    void serialize(StateArchive& archive) { archive(registers_); }

    static constexpr u32 ee_base = 0x1000F200;
    static constexpr u32 ee_end = 0x1000F270;
    static constexpr u32 iop_base = 0x1D000000;

    // Each direction of SIF DMA goes through a FIFO of this many quadwords.
    static constexpr std::size_t fifo_capacity = 8;

    u32 read(u32 offset) const;
    void write_from_ee(u32 offset, u32 value);
    void write_from_iop(u32 offset, u32 value);

private:
    struct Registers {
        u32 ms_com = 0;
        u32 sm_com = 0;
        u32 ms_flag = 0;
        u32 sm_flag = 0;
        u32 control = 0;
    };

    void write(bool from_ee, u32 offset, u32 value);

    Registers registers_;
};

// The EE's view, as a device among its system registers.
class SifEePort : public IoDevice {
public:
    explicit SifEePort(Sif& sif) : sif_{sif} {}

    u128 read(u32 address, unsigned bytes) override;
    void write(u32 address, unsigned bytes, u128 value) override;

private:
    Sif& sif_;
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
