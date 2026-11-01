#pragma once

#include "bus/bus.h"
#include "common/log.h"
#include "common/types.h"
#include "iop/pad.h"
#include "sim/scheduler.h"

#include <array>
#include <deque>
#include <functional>

// The serial port behind controllers and memory cards. A controller sits on port 0. Anything else
// finishes by reporting its peripheral as disconnected.
class Sio2 : public IoDevice {
public:
    static constexpr u32 base_address = 0x1F808000;
    static constexpr u32 mapped_size = 0x1000;

    explicit Sio2(Scheduler& scheduler) : scheduler_{scheduler} {}

    u128 read(u32 address, unsigned bytes) override;
    void write(u32 address, unsigned bytes, u128 value) override;

    // The IOP's DMA channels for SIO2 move bytes through these.
    void write_data(u8 value) { input_.push_back(value); }
    u8 read_data();
    bool replies_ready() const { return replies_ready_; }

    Pad& pad() { return pad_; }

    std::function<void()> on_interrupt;
    std::function<void()> on_replies_ready;

private:
    void start_transfer();
    void run_commands();
    void finish_transfer();
    void reset();

    Scheduler& scheduler_;
    std::array<u32, 16> commands_{};
    std::array<u32, 8> port_control_{};
    std::deque<u8> input_;
    std::deque<u8> replies_;
    bool replies_ready_ = false;
    Pad pad_;
    u32 ctrl_ = 0;
    u32 recv1_ = 0;
    u32 interrupt_status_ = 0;
    logging::FirstSeen warned_;
};
