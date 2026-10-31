#pragma once

#include "bus/bus.h"
#include "common/log.h"
#include "common/types.h"
#include "ee/ee_intc.h"

#include <string>

// The page of EE registers shared by INTC, the console and RDRAM setup. Bus pages are 4 KB, so
// this routes each register to its owner.
//
// Almost nothing is known about RDRAM setup, so MCH_RICM and MCH_DRD follow the logic ps2tek
// records from other emulators: just enough for the BIOS to find its memory.
class EeSystemRegisters : public IoDevice {
public:
    static constexpr u32 base_address = 0x1000F000;
    static constexpr u32 mapped_size = Bus::page_size;

    explicit EeSystemRegisters(EeIntc& intc) : intc_{intc} {}

    u128 read(u32 address, unsigned bytes) override;
    void write(u32 address, unsigned bytes, u128 value) override;

private:
    // The BIOS looks this up in a table of chip revisions, and refuses to boot without a match.
    static constexpr u32 reset_dma_enable = 0x1201;

    u32 read_rdram_response();
    void write_rdram_command(u32 value);
    void write_console(char character);

    EeIntc& intc_;
    std::string console_line_;
    u32 dma_enable_ = reset_dma_enable;
    u32 rdram_command_ = 0;
    u32 rdram_data_ = 0;
    u32 rdram_devices_found_ = 0;
    logging::FirstSeen warned_;
};
