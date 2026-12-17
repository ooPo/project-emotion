#pragma once

#include "bus/bus.h"
#include "common/log.h"
#include "common/state_archive.h"
#include "common/types.h"
#include "iop/disc_boot.h"
#include "iop/disc_image.h"
#include "iop/dvd_timing.h"
#include "sim/scheduler.h"

#include <array>
#include <cstddef>
#include <deque>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// The disc drive's controller. N commands take time and finish with an interrupt, while S commands
// answer immediately through a result FIFO. Read data leaves through IOP DMA channel 3.
class Cdvd : public IoDevice {
public:
    void serialize(StateArchive& archive) {
        archive(config_, config_area_, config_block_, disc_type_, boot_name_, n_params_, read_data_,
                read_sector_number_, read_count_, reading_dvd_, sticky_status_, spindle_, key_,
                decode_, s_params_, s_results_, n_command_, s_command_, interrupt_status_, n_busy_);
        dvd_timing_.serialize(archive);
        if (archive.loading() && disc_type_ != DiscType::None && !read_sector_) {
            throw StateError{"this state had a disc in the drive, so it needs --disc"};
        }
    }

    static constexpr u32 base_address = 0x1F402000;
    static constexpr u32 mapped_size = 0x1000;

    explicit Cdvd(Scheduler& scheduler);

    u128 read(u32 address, unsigned bytes) override;
    void write(u32 address, unsigned bytes, u128 value) override;

    std::function<void()> on_interrupt;
    std::function<void()> on_data_ready;

    enum class DiscType : u8 { None = 0x00, Ps2Cd = 0x12, Ps2Dvd = 0x14 };

    // `layout` gives the table of contents, and `read_raw` whole 2352-byte sectors, for reads
    // that ask for more than the data. Without them, the disc is one data track, and raw
    // sectors are made up around the data.
    using RawSectorReader = std::function<void(u32 sector, std::span<u8> out)>;
    void insert_disc(DiscType type, DiscSectorReader reader, DiscLayout layout = {},
                     RawSectorReader read_raw = {});

    // The DMA channel's side of a read.
    bool data_ready() const { return !read_data_.empty(); }
    u8 read_data();

    // The drive's small settings memory, which outlives a power cycle on real hardware.
    static constexpr std::size_t config_size = 3 * 32 * 16;
    std::span<u8> config() { return config_; }

    // What a later drive answers when asked its console's region (S command 0x36): 15 bytes
    // with the console's own text in them. Zeros unless it's set, which BIOS 2.00 takes. It
    // belongs with the BIOS the machine was made with, so it isn't part of a saved state.
    // The console's model name, which the drive holds as 16 bytes and gives in two halves (S
    // command 0x17 with the half's offset): zeros unless it's set. It belongs with the BIOS the
    // machine was made with, as the region does.
    static constexpr std::size_t model_size = 16;
    void set_model(std::string_view name) {
        model_.fill(0);
        std::ranges::copy(name.substr(0, model_size), model_.begin());
    }
    static constexpr std::size_t region_size = 15;
    void set_region(std::span<const u8, region_size> region) {
        std::ranges::copy(region, region_.begin());
    }

private:
    void start_n_command(u8 command);
    void finish_n_command();
    void start_read(bool dvd);
    void finish_seek();
    void load_sectors();
    void decode(std::span<u8> data) const;
    u8 read_speed() const;
    void read_key();
    void build_toc();
    void run_s_command(u8 command);
    void run_subcommand();
    void open_config();
    void read_config();
    void write_config();
    std::size_t config_offset() const;

    Scheduler& scheduler_;
    EventType data_ready_event_;
    EventType finish_command_event_;
    EventType finish_seek_event_;
    std::array<u8, config_size> config_{};
    u32 config_area_ = 0;
    u32 config_block_ = 0;
    DiscType disc_type_ = DiscType::None;
    DiscSectorReader read_sector_;
    RawSectorReader read_raw_;
    DiscLayout layout_;
    std::string boot_name_;
    std::vector<u8> n_params_;
    std::deque<u8> read_data_;
    u32 read_sector_number_ = 0;
    u32 read_count_ = 0;
    bool reading_dvd_ = false;
    u8 spindle_ = 0;
    u8 sticky_status_ = 0;
    // The clock: the seconds since the start of 2000 that it showed when the machine started.
    // It starts at 2002-01-01 00:00:00 and follows guest time, so that two boots stay
    // identical, and a set moves it. It isn't in a saved state, whose form is kept as it is: a
    // state saved after a set comes back with the clock unset.
    u64 clock_at_start_ = 731u * 86400u;
    u64 guest_seconds() const;
    DvdTiming dvd_timing_;
    std::array<u8, 16> key_{};
    u8 decode_ = 0; // How read sectors are decoded (reg_decode)
    std::vector<u8> s_params_;
    std::deque<u8> s_results_;
    std::array<u8, region_size> region_{};
    std::array<u8, model_size> model_{};
    u8 n_command_ = 0;
    u8 s_command_ = 0;
    u8 interrupt_status_ = 0;
    bool n_busy_ = false;
    logging::FirstSeen warned_;
};
