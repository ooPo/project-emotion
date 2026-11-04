#pragma once

#include "bus/bus.h"
#include "common/log.h"
#include "common/state_archive.h"
#include "common/types.h"
#include "ee/ee_intc.h"
#include "iop/sif.h"

#include <string>

// The page of EE registers shared by INTC, the console and RDRAM setup. Bus pages are 4 KB, so
// this routes each register to its owner.
//
// Almost nothing is known about RDRAM setup, so MCH_RICM and MCH_DRD follow the logic ps2tek
// records from other emulators: just enough for the BIOS to find its memory.
// An undocumented block at 0x1A000000. The kernel writes a short setup sequence here during boot,
// then waits for offset 6 to read nonzero. Nothing else is known about it. PCSX2 cycles that value
// through 0, 1 and 2, by memory, which is all this stub does.
class EeBootStatusRegisters : public IoDevice {
public:
    void serialize(StateArchive& archive) { archive(status_); }

    static constexpr u32 base_address = 0x1A000000;
    static constexpr u32 mapped_size = Bus::page_size;

    u128 read(u32 address, unsigned bytes) override;
    void write(u32, unsigned, u128) override {}

private:
    u32 status_ = 0;
};

class EeSystemRegisters : public IoDevice {
public:
    void serialize(StateArchive& archive) {
        archive(console_line_, dma_enable_, rdram_command_, rdram_data_, rdram_devices_found_);
    }

    static constexpr u32 base_address = 0x1000F000;
    static constexpr u32 mapped_size = Bus::page_size;

    // `sif` is the SIF's registers as the EE reaches them.
    EeSystemRegisters(EeIntc& intc, IoDevice& sif) : intc_{intc}, sif_{sif} {}

    u128 read(u32 address, unsigned bytes) override;
    void write(u32 address, unsigned bytes, u128 value) override;

private:
    // The BIOS looks this up in a table of chip revisions, and refuses to boot without a match.
    static constexpr u32 reset_dma_enable = 0x1201;

    u32 read_rdram_response();
    void write_rdram_command(u32 value);
    void write_console(char character);

    EeIntc& intc_;
    IoDevice& sif_;
    std::string console_line_;
    u32 dma_enable_ = reset_dma_enable;
    u32 rdram_command_ = 0;
    u32 rdram_data_ = 0;
    u32 rdram_devices_found_ = 0;
    logging::FirstSeen warned_;
};
