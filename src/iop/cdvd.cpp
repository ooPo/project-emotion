#include "iop/cdvd.h"

#include "common/usage.h"

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <format>
#include <ranges>
#include <span>
#include <string>

namespace {

constexpr u32 reg_n_command = 0x1F402004;
constexpr u32 reg_n_status = 0x1F402005;
constexpr u32 reg_error = 0x1F402006;
constexpr u32 reg_break = 0x1F402007;
constexpr u32 reg_interrupt_status = 0x1F402008;
constexpr u32 reg_drive_status = 0x1F40200A;
constexpr u32 reg_sticky_status = 0x1F40200B;
constexpr u32 reg_disc_type = 0x1F40200F;
constexpr u32 reg_speed = 0x1F402013;
constexpr u32 reg_s_command = 0x1F402016;
constexpr u32 reg_s_status = 0x1F402017;
constexpr u32 reg_s_result = 0x1F402018;
constexpr u32 reg_key_first = 0x1F402020;
constexpr u32 reg_key_flag = 0x1F402038;

// The key sits in three runs of five registers, eight apart, then a last byte on its own.
constexpr u32 key_run_stride = 8;
constexpr u32 key_run_length = 5;
constexpr std::size_t key_flag_index = 15;
constexpr u32 reg_key_xor = 0x1F402039;
// How the drive decodes the sectors it reads next: bit 0 XORs each byte with the key's fifth, bit 1
// then rotates it right by bits 4 to 6. The BIOS sets it to read a disc's PS2 logo, which is stored
// XORed (docs/discoveries.md).
constexpr u32 reg_decode = 0x1F40203A;
constexpr std::size_t decode_key_index = 4;

constexpr std::size_t read_spindle_param = 9;
constexpr u8 spindle_speed_mask = 0x3F;
constexpr u8 default_dvd_speed = 3;
constexpr u8 default_cd_speed = 5;
constexpr u8 dvd_speed_base = 0xF;

constexpr u8 n_nop = 0x00;
constexpr u8 n_seek = 0x05;
constexpr u8 n_read_cd = 0x06;
constexpr u8 n_read_dvd = 0x08;
constexpr u8 n_read_toc = 0x09;
constexpr u8 n_read_key = 0x0C;

constexpr u8 drive_tray_open = 0x01;
constexpr u8 drive_spinning = 0x02;
constexpr u8 drive_paused = 0x0A;

constexpr std::size_t sector_size = 2048;
constexpr std::size_t dvd_header_size = 12;
constexpr u32 dvd_sector_id_base = 0x30000;
// The ID's first byte, as ECMA-267 lays it out: bit 0 the layer, bit 5 a reflectivity of 40% or
// less, which a dual-layer disc has. A PS2 gives 0 for a single-layer disc's sectors.
constexpr u8 dvd_low_reflectivity = 0x20;
// A table of contents is delivered over DMA like a sector.
constexpr std::size_t cd_toc_size = 1024;
constexpr std::size_t dvd_toc_size = 2064;
constexpr std::size_t read_mode_param = 10; // A CD read's sector size: 2048, 2328 or 2340
constexpr Tick seek_time = 20'000 * ticks_per_iop_cycle;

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
// Three commands of a later drive, which BIOS 2.00 asks and a 1.60 console's drive hasn't got;
// the BIOS waits for ever on two of them if the answer is of any other length. Measured on a
// SCPH-70011 (docs/discoveries.md): 0x1E answers five zeros and 0x22 the ten bytes here. 0x36
// reads the console's region and answers 15 bytes with that console's own text in them: what
// set_region gave, or zeros, which the BIOS takes.
constexpr u8 s_later_remote = 0x1E;
constexpr u8 s_later_wake_time = 0x22;
constexpr u8 s_later_region = 0x36;
constexpr std::size_t later_remote_result_size = 5;
constexpr std::array<u8, 10> later_wake_time_result = {0x00, 0x00, 0xFF, 0xFF, 0xFF,
                                                       0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
constexpr u8 s_open_config = 0x40;
constexpr u8 s_card_auth_first = 0x80;
constexpr std::size_t card_auth_result_size = 16;
constexpr u8 s_read_config = 0x41;
constexpr u8 s_write_config = 0x42;
constexpr u8 s_close_config = 0x43;

constexpr u8 subcommand_mechacon_version = 0x00;

// ps2tek quotes these bytes from PCSX2.
constexpr std::array<u8, 4> mechacon_version = {0x03, 0x06, 0x02, 0x00};

// The clock counts the years 2000 to 2099, as two digits of a year do.
constexpr std::chrono::sys_days rtc_first_day{std::chrono::year{2000} / 1 / 1};
constexpr u32 rtc_century_seconds = 36525u * 86400u;
constexpr u64 ee_cycles_per_second = 294'912'000;

constexpr u32 from_bcd(u8 value) {
    return (value >> 4) * 10u + (value & 0xFu);
}

constexpr u8 to_bcd(u32 value) {
    return static_cast<u8>(((value / 10) << 4) | (value % 10));
}

constexpr std::size_t config_block_size = 16;
constexpr std::size_t config_blocks = 32;
constexpr std::size_t config_areas = 3;
constexpr std::size_t model_half_size = 8;
constexpr Tick n_command_time = 1024 * ticks_per_iop_cycle;

// ECMA-267's error detection on a DVD sector's ID (IED): a Reed-Solomon code of two bytes over
// GF(2^8), with the field's polynomial x^8 + x^4 + x^3 + x^2 + 1 and the code's (x + 1)(x + a).
constexpr std::array<u8, 512> gf_exp = [] {
    std::array<u8, 512> exp{};
    u32 x = 1;
    for (std::size_t i = 0; i < 255; ++i) {
        exp[i] = static_cast<u8>(x);
        x <<= 1;
        if ((x & 0x100) != 0) {
            x ^= 0x11D;
        }
    }
    for (std::size_t i = 255; i < exp.size(); ++i) {
        exp[i] = exp[i - 255];
    }
    return exp;
}();
constexpr std::array<u8, 256> gf_log = [] {
    std::array<u8, 256> log{};
    for (std::size_t i = 0; i < 255; ++i) {
        log[gf_exp[i]] = static_cast<u8>(i);
    }
    return log;
}();

constexpr u8 gf_multiply(u8 a, u8 b) {
    return a == 0 || b == 0 ? u8{0} : gf_exp[gf_log[a] + gf_log[b]];
}

constexpr std::array<u8, 2> dvd_ied(std::span<const u8, 4> id) {
    constexpr u8 g1 = 1 ^ 2; // (x + 1)(x + a) = x^2 + (1 + a)x + a, with a = 2
    constexpr u8 g0 = 2;
    std::array<u8, 2> r{};
    for (const u8 byte : id) {
        const u8 f = byte ^ r[0];
        r = {static_cast<u8>(r[1] ^ gf_multiply(f, g1)), gf_multiply(f, g0)};
    }
    return r;
}

// ECMA-267's error detection code (EDC) on a whole sector but itself: a CRC with the polynomial
// x^32 + x^31 + x^4 + 1, from 0, most significant bit first.
constexpr std::array<u32, 256> edc_table = [] {
    std::array<u32, 256> table{};
    for (u32 i = 0; i < 256; ++i) {
        u32 crc = i << 24;
        for (int bit = 0; bit < 8; ++bit) {
            crc = (crc & 0x80000000u) != 0 ? crc << 1 ^ 0x80000011u : crc << 1;
        }
        table[i] = crc;
    }
    return table;
}();

u32 dvd_edc(std::span<const u8> bytes) {
    u32 crc = 0;
    for (const u8 byte : bytes) {
        crc = crc << 8 ^ edc_table[(crc >> 24 ^ byte) & 0xFF];
    }
    return crc;
}

} // namespace

Cdvd::Cdvd(Scheduler& scheduler)
    : scheduler_{scheduler}, data_ready_event_{scheduler.register_event("cdvd.data_ready",
                                                                        [this](u32) {
                                                                            if (on_data_ready) {
                                                                                on_data_ready();
                                                                            }
                                                                        })},
      finish_command_event_{
          scheduler.register_event("cdvd.finish_command", [this](u32) { finish_n_command(); })},
      finish_seek_event_{
          scheduler.register_event("cdvd.finish_seek", [this](u32) { finish_seek(); })} {}

void Cdvd::insert_disc(DiscType type, DiscSectorReader reader, DiscLayout layout,
                       RawSectorReader read_raw) {
    disc_type_ = type;
    read_sector_ = std::move(reader);
    read_raw_ = std::move(read_raw);
    layout_ = std::move(layout);
    if (layout_.tracks.empty()) {
        layout_.tracks.push_back({});
    }
    boot_name_ = find_disc_boot_name(read_sector_);
    sticky_status_ = drive_tray_open; // The change that software looks for.
}

void Cdvd::start_n_command(u8 command) {
    // A read's sector size and speed matter as much as the command.
    const bool reads = command == n_read_cd || command == n_read_dvd;
    const u32 speed =
        reads && n_params_.size() > read_spindle_param ? n_params_[read_spindle_param] : 0;
    const u32 size = reads && n_params_.size() > 10 ? n_params_[10] : 0;
    usage::note("cdvd.n-command", u64{command} | u64{speed} << 8 | u64{size} << 16, [&] {
        std::string text = std::format("N-{:#04x}", command);
        if (reads) {
            text += std::format(" speed-{:#04x} sector-size-{}", speed, size);
        }
        return text;
    });
    n_command_ = command;
    n_busy_ = true;

    if ((command == n_read_cd || command == n_read_dvd) && disc_type_ != DiscType::None) {
        start_read(command == n_read_dvd);
    } else if (command == n_read_toc && disc_type_ != DiscType::None) {
        build_toc();
        scheduler_.schedule(scheduler_.now() + seek_time, data_ready_event_);
    } else {
        if (command == n_read_key) {
            read_key();
        }
        if (command != n_nop && command != n_seek && warned_(0x100u | command)) {
            logging::info("cdvd", "N command {:#04x}", command);
        }
        Tick done = scheduler_.now() + n_command_time;
        // A seek moves the drive, so that a read there next costs only the shortest seek.
        if (command == n_seek && disc_type_ == DiscType::Ps2Dvd && n_params_.size() >= 4) {
            const u32 sector = u32{n_params_[0]} | u32{n_params_[1]} << 8 |
                               u32{n_params_[2]} << 16 | u32{n_params_[3]} << 24;
            const u64 now = scheduler_.now() / ticks_per_iop_cycle;
            done = std::max(done, dvd_timing_.seek(now, sector) * ticks_per_iop_cycle);
        }
        scheduler_.schedule(done, finish_command_event_);
    }
    // A read's parameters stay until its seek ends, which needs the sector size from them.
    if (command != n_read_cd && command != n_read_dvd) {
        n_params_.clear();
    }
}

// Parameters are a little-endian sector and sector count, then speed and mode bytes.
void Cdvd::start_read(bool dvd) {
    const auto word = [this](std::size_t at) {
        u32 value = 0;
        for (std::size_t i = 0; i < 4 && at + i < n_params_.size(); ++i) {
            value |= u32{n_params_[at + i]} << (i * 8);
        }
        return value;
    };

    read_sector_number_ = word(0);
    read_count_ = word(4);
    reading_dvd_ = dvd;
    spindle_ = n_params_.size() > read_spindle_param ? n_params_[read_spindle_param] : u8{0};
    // CDVDMAN reads a DVD with either command, so the disc decides how long it takes.
    if (disc_type_ != DiscType::Ps2Dvd) {
        // A CD's timing isn't measured yet.
        scheduler_.schedule(scheduler_.now() + seek_time, finish_seek_event_);
        return;
    }
    const u64 now = scheduler_.now() / ticks_per_iop_cycle;
    const u64 ready =
        dvd_timing_.read(now, read_sector_number_, read_count_, layout_.layer1_start.value_or(0));
    scheduler_.schedule(std::max(scheduler_.now(), ready * ticks_per_iop_cycle),
                        finish_seek_event_);
}

void Cdvd::finish_seek() {
    load_sectors();
    n_params_.clear();
    if (read_data_.empty()) {
        finish_n_command();
    } else if (on_data_ready) {
        on_data_ready();
    }
}

// A multiple of the base speed, with DVDs numbered after CDs. PCSX2 is the source for this.
u8 Cdvd::read_speed() const {
    if (disc_type_ == DiscType::None) {
        return 0;
    }

    const bool dvd = disc_type_ == DiscType::Ps2Dvd;
    u8 speed = spindle_ & spindle_speed_mask;

    if (speed == 0) {
        speed = dvd ? default_dvd_speed : default_cd_speed;
    }
    return dvd ? speed + dvd_speed_base : speed - 1;
}

void Cdvd::decode(std::span<u8> data) const {
    const bool xor_key = (decode_ & 1) != 0;
    const bool rotate = (decode_ & 2) != 0;
    const unsigned shift = (decode_ >> 4) & 7;
    for (u8& byte : data) {
        if (xor_key) {
            byte ^= key_[decode_key_index];
        }
        if (rotate) {
            byte = std::rotr(byte, static_cast<int>(shift));
        }
    }
}

void Cdvd::load_sectors() {
    std::array<u8, sector_size> sector{};
    std::array<u8, disc_raw_sector_size> raw{};

    // A CD read can ask for more of each sector than its data: from the subheader, 2328 bytes,
    // or from the header, 2340. PCSX2 is the source for the parameter's values.
    const u8 read_mode = n_params_.size() > read_mode_param ? n_params_[read_mode_param] : u8{0};
    const std::size_t raw_skip = read_mode == 1 ? 24 : read_mode == 2 ? 12 : 0;

    for (u32 i = 0; i < read_count_; ++i) {
        const u32 number = read_sector_number_ + i;

        if (!reading_dvd_ && raw_skip != 0) {
            if (read_raw_) {
                read_raw_(number, raw);
            } else {
                read_sector_(number, sector);
                make_raw_sector(number, sector, raw);
            }
            read_data_.insert(read_data_.end(), raw.begin() + static_cast<std::ptrdiff_t>(raw_skip),
                              raw.end());
            continue;
        }

        read_sector_(number, sector);
        decode(sector);
        if (reading_dvd_) {
            // The second layer of a dual-layer disc numbers its sectors again from the start.
            const bool second = layout_.layer1_start && number >= *layout_.layer1_start;
            const u32 id = (second ? number - *layout_.layer1_start : number) + dvd_sector_id_base;
            std::array<u8, dvd_toc_size> whole{};
            whole[0] = static_cast<u8>((layout_.layer1_start ? dvd_low_reflectivity : 0) |
                                       (second ? 1 : 0));
            whole[1] = static_cast<u8>(id >> 16);
            whole[2] = static_cast<u8>(id >> 8);
            whole[3] = static_cast<u8>(id);
            const std::array<u8, 2> ied = dvd_ied(std::span<const u8, 4>(whole.data(), 4));
            whole[4] = ied[0];
            whole[5] = ied[1];
            // Then six bytes of copyright management, all 0, the data, and the EDC.
            std::ranges::copy(sector, whole.begin() + dvd_header_size);
            const u32 edc = dvd_edc(std::span(whole).first(dvd_header_size + sector_size));
            for (std::size_t b = 0; b < 4; ++b) {
                whole[dvd_header_size + sector_size + b] = static_cast<u8>(edc >> (24 - 8 * b));
            }
            read_data_.insert(read_data_.end(), whole.begin(), whole.end());
            continue;
        }
        read_data_.insert(read_data_.end(), sector.begin(), sector.end());
    }
}

// The table of contents, laid out as PCSX2 lays it out; it hasn't been checked on hardware. A
// DVD's is its physical format information: fixed bytes, and the last sector of the first
// layer. A CD's lists the first and last tracks, the lead-out, and each track's type and start.
void Cdvd::build_toc() {
    const auto msf = [](u32 sector, u8* out) {
        const u32 address = sector + 150;
        out[0] = to_bcd(address / (60 * 75));
        out[1] = to_bcd(address / 75 % 60);
        out[2] = to_bcd(address % 75);
    };

    if (disc_type_ == DiscType::Ps2Dvd) {
        read_data_.assign(dvd_toc_size, 0);
        const bool dual = layout_.layer1_start.has_value();
        const std::array<u8, 20> fixed = {u8(dual ? 0x24 : 0x04),
                                          0x02,
                                          0xF2,
                                          0x00,
                                          u8(dual ? 0x41 : 0x86),
                                          u8(dual ? 0x95 : 0x72),
                                          0,
                                          0,
                                          0,
                                          0,
                                          0,
                                          0,
                                          0x01,
                                          0x02,
                                          u8(dual ? 0x21 : 0x01),
                                          u8(dual ? 0x10 : 0x00),
                                          0x00,
                                          0x03,
                                          0x00,
                                          0x00};
        std::ranges::copy(fixed, read_data_.begin());
        const u32 last = (dual ? *layout_.layer1_start : layout_.sectors) + dvd_sector_id_base - 1;
        for (u32 i = 0; i < 4; ++i) {
            read_data_[20 + i] = static_cast<u8>(last >> (24 - 8 * i));
        }
        // It ends with an EDC over the rest, as a sector does.
        std::array<u8, dvd_toc_size - 4> body{};
        std::copy_n(read_data_.begin(), body.size(), body.begin());
        const u32 edc = dvd_edc(body);
        for (std::size_t b = 0; b < 4; ++b) {
            read_data_[body.size() + b] = static_cast<u8>(edc >> (24 - 8 * b));
        }
        return;
    }

    std::vector<u8> toc(cd_toc_size, 0);
    const u32 first = layout_.tracks.front().number;
    const u32 last = layout_.tracks.back().number;
    toc[0] = 0x41;
    toc[2] = 0xA0;
    toc[7] = to_bcd(first);
    toc[12] = 0xA1;
    toc[17] = to_bcd(last);
    toc[22] = 0xA2;
    msf(layout_.sectors, &toc[27]);
    for (const DiscTrack& track : layout_.tracks) {
        const std::size_t at = std::size_t{track.number} * 10 + 30;
        if (at + 10 > toc.size()) {
            break;
        }
        toc[at] = track.audio ? 0x01 : track.mode == 2 ? 0x61 : 0x41;
        toc[at + 2] = to_bcd(track.number);
        msf(track.start, &toc[at + 7]);
    }
    read_data_.assign(toc.begin(), toc.end());
}

// A pressed disc's key comes from an area that can't be read as data, so an image doesn't have it.
// It can be worked out instead, as it's only a spelling of the boot program's name. Parameters are
// a byte, a word, and then the mode.
void Cdvd::read_key() {
    constexpr std::size_t mode_offset = 3;
    constexpr u32 extended_mode = 75;

    if (disc_type_ == DiscType::None) {
        key_.fill(0);
        return;
    }

    u32 mode = 0;
    for (std::size_t i = 0; i < 4 && mode_offset + i < n_params_.size(); ++i) {
        mode |= u32{n_params_[mode_offset + i]} << (i * 8);
    }
    key_ = disc_key_for(boot_name_, mode == extended_mode);
}

u8 Cdvd::read_data() {
    if (read_data_.empty()) {
        return 0;
    }

    const u8 value = read_data_.front();
    read_data_.pop_front();
    if (read_data_.empty()) {
        finish_n_command();
    }
    return value;
}

void Cdvd::finish_n_command() {
    n_busy_ = false;
    interrupt_status_ |= interrupt_command_complete;
    if (on_interrupt) {
        on_interrupt();
    }
}

u64 Cdvd::guest_seconds() const {
    return scheduler_.now() / (ee_cycles_per_second * ticks_per_ee_cycle);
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
    const u32 subcommand = command == s_subcommand && !s_params_.empty() ? s_params_[0] : 0;
    usage::note("cdvd.s-command", u64{command} | u64{subcommand} << 8, [&] {
        return command == s_subcommand ? std::format("S-{:#04x}-{:#04x}", command, subcommand)
                                       : std::format("S-{:#04x}", command);
    });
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
        const u64 total = (clock_at_start_ + guest_seconds()) % rtc_century_seconds;
        const std::chrono::year_month_day date{rtc_first_day + std::chrono::days{total / 86400}};
        const auto year = static_cast<u32>(static_cast<int>(date.year()) - 2000);

        s_results_ = {0,
                      to_bcd(static_cast<u32>(total % 60)),
                      to_bcd(static_cast<u32>(total / 60 % 60)),
                      to_bcd(static_cast<u32>(total / 3600 % 24)),
                      0,
                      to_bcd(static_cast<unsigned>(date.day())),
                      to_bcd(static_cast<unsigned>(date.month())),
                      to_bcd(year)};
        break;
    }
    case s_write_rtc: {
        // The seven bytes a read gives after its first, in the same order. A date there
        // isn't, or too few bytes, leaves the clock as it was.
        s_results_.push_back(0);
        {
            std::string bytes;
            for (const u8 byte : s_params_) {
                bytes += std::format(" {:02x}", byte);
            }
            logging::info("cdvd", "the clock is set with{}", bytes);
        }
        if (s_params_.size() < 7) {
            break;
        }
        const std::chrono::year_month_day date{
            std::chrono::year{2000 + static_cast<int>(from_bcd(s_params_[6]))},
            std::chrono::month{from_bcd(s_params_[5] & 0x7F)},
            std::chrono::day{from_bcd(s_params_[4])}};
        const u32 in_the_day =
            from_bcd(s_params_[2]) * 3600 + from_bcd(s_params_[1]) * 60 + from_bcd(s_params_[0]);
        if (!date.ok() || in_the_day >= 86400) {
            break;
        }
        const u64 days = static_cast<u64>((std::chrono::sys_days{date} - rtc_first_day).count());
        // Kept as where the clock was when the machine started, so that it goes on counting
        clock_at_start_ = (days * 86400 + in_the_day + rtc_century_seconds -
                           guest_seconds() % rtc_century_seconds) %
                          rtc_century_seconds;
        break;
    }
    case s_forbid_dvd: s_results_.push_back(5); break;
    case s_read_model: {
        // A byte of 0 and the half of the name at the offset given, the first with none given.
        const std::size_t offset =
            !s_params_.empty() && s_params_[0] == model_half_size ? model_half_size : 0;
        s_results_.push_back(0);
        s_results_.insert(s_results_.end(), model_.begin() + static_cast<std::ptrdiff_t>(offset),
                          model_.begin() + static_cast<std::ptrdiff_t>(offset + model_half_size));
        break;
    }
    case s_boot_certify: s_results_.push_back(1); break;
    case s_later_remote: s_results_.insert(s_results_.end(), later_remote_result_size, 0); break;
    case s_later_wake_time:
        s_results_.insert(s_results_.end(), later_wake_time_result.begin(),
                          later_wake_time_result.end());
        break;
    case s_later_region: s_results_.insert(s_results_.end(), region_.begin(), region_.end()); break;
    case s_open_config: open_config(); break;
    case s_read_config: read_config(); break;
    case s_write_config: write_config(); break;
    case s_update_sticky_flags:
        sticky_status_ = 0;
        s_results_.push_back(0);
        break;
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

    if (address >= reg_key_first && address < reg_key_flag) {
        const u32 offset = address - reg_key_first;
        const u32 run = offset / key_run_stride;
        const u32 index = offset % key_run_stride;
        if (index < key_run_length) {
            value.words[0] = key_[run * key_run_length + index];
        }
        return value;
    }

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
    case reg_key_flag: value.words[0] = key_[key_flag_index]; break;
    case reg_key_xor: break; // The key isn't scrambled.
    case reg_decode: value.words[0] = decode_; break;
    case reg_error: break;
    case reg_drive_status:
        if (disc_type_ != DiscType::None) {
            value.words[0] = n_busy_ ? drive_spinning : drive_paused;
        }
        break;
    case reg_sticky_status: value.words[0] = sticky_status_; break;
    case reg_disc_type: value.words[0] = static_cast<u8>(disc_type_); break;
    case reg_speed: value.words[0] = read_speed(); break;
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
    case reg_n_status: n_params_.push_back(written); break;
    case reg_break: break;
    case reg_interrupt_status: interrupt_status_ &= ~written; break;
    case reg_s_command: run_s_command(written); break;
    case reg_s_status: s_params_.push_back(written); break;
    case reg_decode: decode_ = written; break;
    default:
        if (warned_(address)) {
            logging::warn("cdvd", "unknown {}-byte register write at {:#010x}", bytes, address);
        }
        break;
    }
}
