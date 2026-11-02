#include "iop/cdvd.h"

#include <algorithm>
#include <array>
#include <ranges>

namespace {

constexpr u32 reg_n_command = 0x1F402004;
constexpr u32 reg_n_status = 0x1F402005;
constexpr u32 reg_error = 0x1F402006;
constexpr u32 reg_break = 0x1F402007;
constexpr u32 reg_interrupt_status = 0x1F402008;
constexpr u32 reg_drive_status = 0x1F40200A;
constexpr u32 reg_sticky_status = 0x1F40200B;
constexpr u32 reg_disc_type = 0x1F40200F;
constexpr u32 reg_s_command = 0x1F402016;
constexpr u32 reg_s_status = 0x1F402017;
constexpr u32 reg_s_result = 0x1F402018;

constexpr u8 n_status_ready = 1u << 6;
constexpr u8 n_status_busy = 1u << 7;
constexpr u8 s_status_no_data = 1u << 6;
constexpr u8 interrupt_command_complete = 1u << 1;

constexpr u8 s_subcommand = 0x03;
constexpr u8 s_update_sticky_flags = 0x05;
constexpr u8 s_read_rtc = 0x08;
constexpr u8 s_write_rtc = 0x09;
constexpr u8 s_forbid_dvd = 0x15;
constexpr u8 s_read_model = 0x17;
constexpr u8 s_boot_certify = 0x1A;
constexpr u8 s_open_config = 0x40;
constexpr u8 s_card_auth_first = 0x80;
constexpr std::size_t card_auth_result_size = 16;
constexpr u8 s_read_config = 0x41;
constexpr u8 s_write_config = 0x42;
constexpr u8 s_close_config = 0x43;

constexpr u8 subcommand_mechacon_version = 0x00;

// ps2tek quotes these bytes from PCSX2.
constexpr std::array<u8, 4> mechacon_version = {0x03, 0x06, 0x02, 0x00};

// The clock starts at 2002-01-01 00:00:00 and follows guest time, so that two boots stay identical.
constexpr u8 rtc_start_month = 1;
constexpr u8 rtc_start_year = 2;
constexpr u32 rtc_days_per_month = 28;
constexpr u64 ee_cycles_per_second = 294'912'000;

constexpr u8 to_bcd(u32 value) {
    return static_cast<u8>(((value / 10) << 4) | (value % 10));
}

constexpr std::size_t config_block_size = 16;
constexpr std::size_t config_blocks = 32;
constexpr std::size_t config_areas = 3;
constexpr std::size_t model_result_size = 9;
constexpr Tick n_command_time = 1024 * ticks_per_iop_cycle;

} // namespace

void Cdvd::start_n_command(u8 command) {
    n_command_ = command;
    n_busy_ = true;
    scheduler_.schedule(scheduler_.now() + n_command_time, [this] { finish_n_command(); });
}

void Cdvd::finish_n_command() {
    n_busy_ = false;
    interrupt_status_ |= interrupt_command_complete;
    if (on_interrupt) {
        on_interrupt();
    }
}

void Cdvd::run_subcommand() {
    const u8 subcommand = s_params_.empty() ? u8{0} : s_params_[0];

    if (subcommand == subcommand_mechacon_version) {
        s_results_.insert(s_results_.end(), mechacon_version.begin(), mechacon_version.end());
        return;
    }
    if (warned_(u32{s_subcommand} << 8 | subcommand)) {
        logging::warn("cdvd", "unknown S subcommand {:#04x}", subcommand);
    }
    s_results_.push_back(0);
}

// Parameters are a mode, an area and a block count. Which area holds what isn't documented, so
// each one is a plain array of blocks.
void Cdvd::open_config() {
    config_area_ = s_params_.size() > 1 ? s_params_[1] : 0;
    config_block_ = 0;
    s_results_.push_back(0);
}

std::size_t Cdvd::config_offset() const {
    return ((config_area_ % config_areas) * config_blocks + config_block_ % config_blocks) *
           config_block_size;
}

void Cdvd::read_config() {
    const auto block = config_.begin() + static_cast<std::ptrdiff_t>(config_offset());
    s_results_.insert(s_results_.end(), block, block + config_block_size);
    ++config_block_;
}

void Cdvd::write_config() {
    std::ranges::copy(s_params_ | std::views::take(config_block_size),
                      config_.begin() + static_cast<std::ptrdiff_t>(config_offset()));
    ++config_block_;
    s_results_.push_back(0);
}

void Cdvd::run_s_command(u8 command) {
    s_command_ = command;
    s_results_.clear();

    // MagicGate asks the mechanism to check a memory card with these. The real ones are
    // cryptography, but SECRMAN only needs to see a first byte of zero, which means success.
    if ((command & 0xF0) == s_card_auth_first) {
        s_results_.assign(card_auth_result_size, 0);
        s_params_.clear();
        return;
    }

    switch (command) {
    case s_subcommand: run_subcommand(); break;
    case s_read_rtc: {
        const u64 total = scheduler_.now() / (ee_cycles_per_second * ticks_per_ee_cycle);
        const auto seconds = static_cast<u32>(total % 60);
        const auto minutes = static_cast<u32>(total / 60 % 60);
        const auto hours = static_cast<u32>(total / 3600 % 24);
        const auto day = static_cast<u32>(total / 86400 % rtc_days_per_month) + 1;

        s_results_ = {0, to_bcd(seconds), to_bcd(minutes), to_bcd(hours),
                      0, to_bcd(day),     rtc_start_month, rtc_start_year};
        break;
    }
    case s_forbid_dvd: s_results_.push_back(5); break;
    case s_read_model: s_results_.insert(s_results_.end(), model_result_size, 0); break;
    case s_boot_certify: s_results_.push_back(1); break;
    case s_open_config: open_config(); break;
    case s_read_config: read_config(); break;
    case s_write_config: write_config(); break;
    case s_update_sticky_flags:
    case s_write_rtc:
    case s_close_config: s_results_.push_back(0); break;
    default:
        if (warned_(command)) {
            logging::warn("cdvd", "unknown S command {:#04x}", command);
        }
        s_results_.push_back(0);
        break;
    }
    s_params_.clear();
}

u128 Cdvd::read(u32 address, unsigned bytes) {
    u128 value{};

    switch (address) {
    case reg_n_command: value.words[0] = n_command_; break;
    case reg_n_status: value.words[0] = n_busy_ ? n_status_busy : n_status_ready; break;
    case reg_interrupt_status: value.words[0] = interrupt_status_; break;
    case reg_s_command: value.words[0] = s_command_; break;
    case reg_s_status: value.words[0] = s_results_.empty() ? s_status_no_data : 0; break;
    case reg_s_result:
        if (!s_results_.empty()) {
            value.words[0] = s_results_.front();
            s_results_.pop_front();
        }
        break;
    case reg_error:
    case reg_drive_status:
    case reg_sticky_status:
    case reg_disc_type: break; // No disc, no error, nothing spinning.
    default:
        if (warned_(address)) {
            logging::warn("cdvd", "unknown {}-byte register read at {:#010x}", bytes, address);
        }
        break;
    }
    return value;
}

void Cdvd::write(u32 address, unsigned bytes, u128 value) {
    const u8 written = value.bytes[0];

    switch (address) {
    case reg_n_command: start_n_command(written); break;
    case reg_n_status: break; // Parameters, which nothing needs with no disc.
    case reg_break: break;
    case reg_interrupt_status: interrupt_status_ &= ~written; break;
    case reg_s_command: run_s_command(written); break;
    case reg_s_status: s_params_.push_back(written); break;
    default:
        if (warned_(address)) {
            logging::warn("cdvd", "unknown {}-byte register write at {:#010x}", bytes, address);
        }
        break;
    }
}
