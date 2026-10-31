#include "gs/gs.h"

#include "common/bits.h"

#include <algorithm>

namespace {

constexpr u32 csr_address = 0x12001000;
constexpr u32 imr_address = 0x12001010;
constexpr u32 busdir_address = 0x12001040;
constexpr u32 siglblid_address = 0x12001080;
constexpr u32 privileged_stride = 0x10;

constexpr u64 csr_signal = 1u << 0;
constexpr u64 csr_finish = 1u << 1;
constexpr u64 csr_hsync = 1u << 2;
constexpr u64 csr_vsync = 1u << 3;
constexpr u64 csr_flags = 0x1F;
constexpr u64 csr_reset = 1u << 9;
constexpr u64 csr_field = 1u << 13;
constexpr u64 csr_fifo_empty = 1u << 14;

// These identify the chip. They come from PCSX2 by memory, and need confirming on hardware.
constexpr u64 csr_revision = 0x1B;
constexpr u64 csr_id = 0x55;

constexpr unsigned imr_shift = 8; // IMR's mask bits sit eight above the CSR flags

constexpr u32 lines_in_even_field = 262;
constexpr u32 lines_in_odd_field = 263;
constexpr Tick hblank_length = Gs::ticks_per_line / 6;

constexpr u32 transfer_host_to_local = 0;
constexpr u32 transfer_local_to_host = 1;
constexpr u32 transfer_local_to_local = 2;

constexpr u32 coordinate_range = 2048;

} // namespace

Gs::Gs(Scheduler& scheduler) : scheduler_{scheduler} {
    scheduler_.schedule(ticks_per_line, [this] { begin_line(); });
}

void Gs::raise_status(u32 flag) {
    const bool newly_set = (csr_ & flag) == 0;
    const bool unmasked = (imr_ & (u64{flag} << imr_shift)) == 0;

    csr_ |= flag;

    if (newly_set && unmasked && on_interrupt) {
        on_interrupt();
    }
}

void Gs::begin_line() {
    const Tick now = scheduler_.now();
    const u32 lines = odd_field_ ? lines_in_odd_field : lines_in_even_field;

    raise_status(csr_hsync);
    if (on_hblank) {
        on_hblank(true);
    }

    ++line_;

    if (line_ == display_lines) {
        raise_status(csr_vsync);
        if (on_vblank) {
            on_vblank(true);
        }
    } else if (line_ >= lines) {
        line_ = 0;
        odd_field_ = !odd_field_;
        if (on_vblank) {
            on_vblank(false);
        }
    }

    scheduler_.schedule(now + hblank_length, [this] { end_hblank(); });
    scheduler_.schedule(now + ticks_per_line, [this] { begin_line(); });
}

void Gs::end_hblank() {
    if (on_hblank) {
        on_hblank(false);
    }
}

void Gs::write_register(u8 address, u64 value) {
    registers_[address] = value;

    switch (address) {
    case reg_trxdir: start_transfer(static_cast<u32>(value & 3)); break;
    case reg_hwreg:
        if (transfer_active_) {
            write_transfer_bytes(value);
        }
        break;
    case reg_signal: {
        const u32 mask = static_cast<u32>(value >> 32);
        signal_id_ = (signal_id_ & ~mask) | (static_cast<u32>(value) & mask);
        raise_status(csr_signal);
        break;
    }
    case reg_finish: raise_status(csr_finish); break;
    case reg_label: {
        const u32 mask = static_cast<u32>(value >> 32);
        label_id_ = (label_id_ & ~mask) | (static_cast<u32>(value) & mask);
        break;
    }
    default: break;
    }
}

void Gs::start_transfer(u32 direction) {
    transfer_x_ = 0;
    transfer_y_ = 0;
    transfer_bytes_.clear();
    transfer_active_ = false;

    switch (direction) {
    case transfer_host_to_local:
    case transfer_local_to_host: transfer_active_ = true; break;
    case transfer_local_to_local: copy_local_to_local(); break;
    default: break;
    }
}

void Gs::advance_transfer() {
    const u64 size = registers_[reg_trxreg];

    if (++transfer_x_ >= bits(size, 11, 0)) {
        transfer_x_ = 0;
        if (++transfer_y_ >= bits(size, 43, 32)) {
            transfer_active_ = false;
        }
    }
}

void Gs::write_transfer_pixel(u32 value) {
    const u64 buffer = registers_[reg_bitbltbuf];
    const u64 position = registers_[reg_trxpos];

    vram_.write_pixel(
        static_cast<Psm>(bits(buffer, 61, 56)), static_cast<u32>(bits(buffer, 45, 32)),
        static_cast<u32>(bits(buffer, 53, 48)),
        (static_cast<u32>(bits(position, 42, 32)) + transfer_x_) % coordinate_range,
        (static_cast<u32>(bits(position, 58, 48)) + transfer_y_) % coordinate_range, value);
    advance_transfer();
}

// Transfer data packs pixels with no regard for doublewords, so bytes queue between writes.
void Gs::write_transfer_bytes(u64 value) {
    for (unsigned i = 0; i < 8; ++i) {
        transfer_bytes_.push_back(static_cast<u8>(value >> (i * 8)));
    }

    const auto psm = static_cast<Psm>(bits(registers_[reg_bitbltbuf], 61, 56));
    const unsigned pixel_bits = transfer_bits_per_pixel(psm);
    const std::size_t pixel_bytes = pixel_bits / 8;
    std::size_t used = 0;

    if (pixel_bits == 4) {
        for (; used < transfer_bytes_.size() && transfer_active_; ++used) {
            write_transfer_pixel(transfer_bytes_[used] & 0xF);
            if (transfer_active_) {
                write_transfer_pixel(transfer_bytes_[used] >> 4);
            }
        }
    } else {
        while (used + pixel_bytes <= transfer_bytes_.size() && transfer_active_) {
            u32 pixel = 0;
            for (std::size_t i = 0; i < pixel_bytes; ++i) {
                pixel |= u32{transfer_bytes_[used + i]} << (i * 8);
            }
            write_transfer_pixel(pixel);
            used += pixel_bytes;
        }
    }

    transfer_bytes_.erase(transfer_bytes_.begin(),
                          transfer_bytes_.begin() + static_cast<std::ptrdiff_t>(used));
}

u32 Gs::read_transfer_pixel() {
    const u64 buffer = registers_[reg_bitbltbuf];
    const u64 position = registers_[reg_trxpos];

    const u32 value = vram_.read_pixel(
        static_cast<Psm>(bits(buffer, 29, 24)), static_cast<u32>(bits(buffer, 13, 0)),
        static_cast<u32>(bits(buffer, 21, 16)),
        (static_cast<u32>(bits(position, 10, 0)) + transfer_x_) % coordinate_range,
        (static_cast<u32>(bits(position, 26, 16)) + transfer_y_) % coordinate_range);

    advance_transfer();
    return value;
}

u64 Gs::read_hwreg() {
    const auto psm = static_cast<Psm>(bits(registers_[reg_bitbltbuf], 29, 24));
    const unsigned pixel_bits = transfer_bits_per_pixel(psm);
    const std::size_t pixel_bytes = pixel_bits / 8;

    while (transfer_bytes_.size() < 8 && transfer_active_) {
        if (pixel_bits == 4) {
            const u32 low = read_transfer_pixel();
            const u32 high = transfer_active_ ? read_transfer_pixel() : 0;
            transfer_bytes_.push_back(static_cast<u8>(low | (high << 4)));
        } else {
            const u32 pixel = read_transfer_pixel();
            for (std::size_t i = 0; i < pixel_bytes; ++i) {
                transfer_bytes_.push_back(static_cast<u8>(pixel >> (i * 8)));
            }
        }
    }

    u64 value = 0;
    const std::size_t available = std::min<std::size_t>(transfer_bytes_.size(), 8);
    for (std::size_t i = 0; i < available; ++i) {
        value |= u64{transfer_bytes_[i]} << (i * 8);
    }
    transfer_bytes_.erase(transfer_bytes_.begin(),
                          transfer_bytes_.begin() + static_cast<std::ptrdiff_t>(available));
    return value;
}

void Gs::copy_local_to_local() {
    const u64 buffer = registers_[reg_bitbltbuf];
    const u64 position = registers_[reg_trxpos];
    const u64 size = registers_[reg_trxreg];

    const auto source_psm = static_cast<Psm>(bits(buffer, 29, 24));
    const auto source_base = static_cast<u32>(bits(buffer, 13, 0));
    const auto source_width = static_cast<u32>(bits(buffer, 21, 16));
    const auto destination_psm = static_cast<Psm>(bits(buffer, 61, 56));
    const auto destination_base = static_cast<u32>(bits(buffer, 45, 32));
    const auto destination_width = static_cast<u32>(bits(buffer, 53, 48));

    const auto source_x = static_cast<u32>(bits(position, 10, 0));
    const auto source_y = static_cast<u32>(bits(position, 26, 16));
    const auto destination_x = static_cast<u32>(bits(position, 42, 32));
    const auto destination_y = static_cast<u32>(bits(position, 58, 48));
    const auto order = static_cast<u32>(bits(position, 60, 59));

    const auto width = static_cast<u32>(bits(size, 11, 0));
    const auto height = static_cast<u32>(bits(size, 43, 32));

    for (u32 row = 0; row < height; ++row) {
        const u32 y = (order & 1) != 0 ? height - 1 - row : row;
        for (u32 column = 0; column < width; ++column) {
            const u32 x = (order & 2) != 0 ? width - 1 - column : column;
            const u32 pixel = vram_.read_pixel(source_psm, source_base, source_width,
                                               (source_x + x) % coordinate_range,
                                               (source_y + y) % coordinate_range);
            vram_.write_pixel(destination_psm, destination_base, destination_width,
                              (destination_x + x) % coordinate_range,
                              (destination_y + y) % coordinate_range, pixel);
        }
    }
}

u128 Gs::read(u32 address, unsigned) {
    u128 value{};

    switch (address) {
    case csr_address:
        value.dwords[0] = (csr_ & csr_flags) | (odd_field_ ? csr_field : 0) | csr_fifo_empty |
                          (csr_revision << 16) | (csr_id << 24);
        break;
    case imr_address: value.dwords[0] = imr_; break;
    case busdir_address: value.dwords[0] = busdir_; break;
    case siglblid_address: value.dwords[0] = u64{signal_id_} | (u64{label_id_} << 32); break;
    default: {
        const u32 index = (address - base_address) / privileged_stride;
        if (index < privileged_.size()) {
            value.dwords[0] = privileged_[index];
        } else if (warned_(address)) {
            logging::warn("gs", "unknown register read at {:#010x}", address);
        }
        break;
    }
    }
    return value;
}

void Gs::write(u32 address, unsigned, u128 value) {
    const u64 written = value.dwords[0];

    switch (address) {
    case csr_address:
        csr_ &= ~(written & csr_flags);
        if ((written & csr_reset) != 0) {
            csr_ = 0;
            transfer_active_ = false;
        }
        break;
    case imr_address: imr_ = written; break;
    case busdir_address: busdir_ = written; break;
    case siglblid_address:
        signal_id_ = static_cast<u32>(written);
        label_id_ = static_cast<u32>(written >> 32);
        break;
    default: {
        const u32 index = (address - base_address) / privileged_stride;
        if (index < privileged_.size()) {
            privileged_[index] = written;
        } else if (warned_(address)) {
            logging::warn("gs", "unknown register write at {:#010x}", address);
        }
        break;
    }
    }
}
