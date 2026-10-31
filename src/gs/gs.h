#pragma once

#include "bus/bus.h"
#include "common/log.h"
#include "common/types.h"
#include "gs/vram.h"
#include "sim/scheduler.h"

#include <array>
#include <functional>
#include <vector>

// The GS as the rest of the machine sees it: registers, video timing and local memory. Timing
// comes only from guest time, so it can't depend on how fast pixels are drawn.
class Gs : public IoDevice {
public:
    static constexpr u32 base_address = 0x12000000;
    static constexpr u32 mapped_size = 0x2000;

    static constexpr Tick ticks_per_line = 9372 * ticks_per_bus_cycle; // About 15.734 kHz, NTSC
    static constexpr u32 display_lines = 240;

    // General registers, from the GIF.
    static constexpr u8 reg_bitbltbuf = 0x50;
    static constexpr u8 reg_trxpos = 0x51;
    static constexpr u8 reg_trxreg = 0x52;
    static constexpr u8 reg_trxdir = 0x53;
    static constexpr u8 reg_hwreg = 0x54;
    static constexpr u8 reg_signal = 0x60;
    static constexpr u8 reg_finish = 0x61;
    static constexpr u8 reg_label = 0x62;

    explicit Gs(Scheduler& scheduler);

    void write_register(u8 address, u64 value);
    u64 general_register(u8 address) const { return registers_[address]; }

    // The next doubleword of a VRAM to host transfer.
    u64 read_hwreg();

    u128 read(u32 address, unsigned bytes) override;
    void write(u32 address, unsigned bytes, u128 value) override;

    Vram& vram() { return vram_; }

    std::function<void()> on_interrupt;
    std::function<void(bool)> on_hblank;
    std::function<void(bool)> on_vblank;

private:
    void begin_line();
    void end_hblank();
    void raise_status(u32 flag);
    void start_transfer(u32 direction);
    void write_transfer_bytes(u64 value);
    void write_transfer_pixel(u32 value);
    u32 read_transfer_pixel();
    void advance_transfer();
    void copy_local_to_local();

    Scheduler& scheduler_;
    Vram vram_;
    std::array<u64, 256> registers_{};
    std::array<u64, 16> privileged_{};

    u64 csr_ = 0;
    u64 imr_ = 0x7F00;
    u64 busdir_ = 0;
    u32 signal_id_ = 0;
    u32 label_id_ = 0;

    u32 line_ = 0;
    bool odd_field_ = false;

    bool transfer_active_ = false;
    u32 transfer_x_ = 0;
    u32 transfer_y_ = 0;
    std::vector<u8> transfer_bytes_;
    logging::FirstSeen warned_;
};
