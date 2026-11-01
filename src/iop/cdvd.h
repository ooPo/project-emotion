#pragma once

#include "bus/bus.h"
#include "common/log.h"
#include "common/types.h"
#include "sim/scheduler.h"

#include <array>
#include <cstddef>
#include <deque>
#include <functional>
#include <span>
#include <vector>

// The disc drive's controller, with no disc in it. N commands finish with an interrupt, and S
// commands answer immediately through a result FIFO.
class Cdvd : public IoDevice {
public:
    static constexpr u32 base_address = 0x1F402000;
    static constexpr u32 mapped_size = 0x1000;

    explicit Cdvd(Scheduler& scheduler) : scheduler_{scheduler} {}

    u128 read(u32 address, unsigned bytes) override;
    void write(u32 address, unsigned bytes, u128 value) override;

    std::function<void()> on_interrupt;

    // The drive's small settings memory, which outlives a power cycle on real hardware.
    static constexpr std::size_t config_size = 3 * 32 * 16;
    std::span<u8> config() { return config_; }

private:
    void start_n_command(u8 command);
    void finish_n_command();
    void run_s_command(u8 command);
    void run_subcommand();
    void open_config();
    void read_config();
    void write_config();
    std::size_t config_offset() const;

    Scheduler& scheduler_;
    std::array<u8, config_size> config_{};
    u32 config_area_ = 0;
    u32 config_block_ = 0;
    std::vector<u8> s_params_;
    std::deque<u8> s_results_;
    u8 n_command_ = 0;
    u8 s_command_ = 0;
    u8 interrupt_status_ = 0;
    bool n_busy_ = false;
    logging::FirstSeen warned_;
};
