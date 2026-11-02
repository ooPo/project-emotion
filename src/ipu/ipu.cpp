#include "ipu/ipu.h"

#include "common/bits.h"

#include <algorithm>
#include <cstring>
#include <optional>

namespace {

constexpr u32 reg_command = 0x00;
constexpr u32 reg_control = 0x10;
constexpr u32 reg_bit_pointer = 0x20;
constexpr u32 reg_top = 0x30;
constexpr u32 page_mask = 0xFFF;

constexpr u32 fifo_write_offset = 0x10;

constexpr u64 busy_bit = u64{1} << 63;
constexpr u32 control_busy = 1u << 31;
constexpr u32 control_reset = 1u << 30;
constexpr u32 control_writable = 0x07F30000;
constexpr u32 control_coded_blocks_low = 8;
constexpr u32 control_error_code = 1u << 14;
constexpr u32 control_start_code = 1u << 15;

constexpr Tick retry_delay = 64 * ticks_per_bus_cycle;

constexpr u32 top_bits = 32;

constexpr u32 csc_format_rgb16 = 1u << 27;
constexpr u32 csc_dither = 1u << 26;

// Fields of IPU_CTRL.
constexpr u32 control_dc_precision_high = 17;
constexpr u32 control_dc_precision_low = 16;
constexpr u32 control_alternate_scan = 20;
constexpr u32 control_table_one = 21;
constexpr u32 control_nonlinear_scale = 22;
constexpr u32 control_mpeg1 = 23;

// Fields of the BDEC command.
constexpr u32 bdec_intra = 27;
constexpr u32 bdec_reset_dc = 26;
constexpr u32 bdec_field_dct = 25;

constexpr u32 macroblock_size = 16;
constexpr u32 luma_bytes = macroblock_size * macroblock_size;
constexpr u32 chroma_size = 8;

constexpr u32 alpha_opaque = 0x80;
constexpr u32 alpha_translucent = 0x40;

// The colour conversion's weights, with 7 fraction bits, which keep only 1 bit of each product.
constexpr s32 csc_luma = 0x095;
constexpr s32 csc_cr_to_r = 0x0CC;
constexpr s32 csc_cr_to_g = 0x068;
constexpr s32 csc_cb_to_g = 0x032;
constexpr s32 csc_cb_to_b = 0x102;
constexpr s32 csc_fraction_mask = 0x3F;
constexpr s32 csc_shift = 7;
constexpr s32 csc_half = 1 << (csc_shift - 1);

u8 clamped_byte(s32 value) {
    return static_cast<u8>(std::clamp(value, 0, 255));
}

u32 skip_bits_of(u32 command) {
    return bits(command, 5, 0);
}

} // namespace

void Ipu::attach() {
    if (input.connected()) {
        input.set_on_data([this] { pump(); });
    }
}

void Ipu::reset() {
    const bool was_busy = busy_;

    stream_.clear();
    while (input.connected() && input.try_pop()) {
    }
    pending_output_.clear();
    busy_ = false;
    progress_ = 0;
    skipped_forward_ = false;
    start_code_ = false;
    error_code_ = false;

    if (was_busy && on_interrupt) {
        on_interrupt();
    }
}

void Ipu::finish() {
    busy_ = false;
    if (on_interrupt) {
        on_interrupt();
    }
}

void Ipu::retry_later() {
    if (!retry_scheduled_) {
        retry_scheduled_ = true;
        scheduler_.schedule(scheduler_.now() + retry_delay, [this] {
            retry_scheduled_ = false;
            pump();
        });
    }
}

// Draws from the input port only as bits are needed, so the DMA channel feels the FIFO fill up.
bool Ipu::need_bits(u32 count) {
    while (stream_.available() < count) {
        const std::optional<u128> quadword = input.connected() ? input.try_pop() : std::nullopt;

        if (!quadword) {
            return false;
        }
        stream_.feed(*quadword);
    }
    return true;
}

bool Ipu::flush_output() {
    while (!pending_output_.empty()) {
        if (!output.connected() || output.full()) {
            return false;
        }
        output.try_push(pending_output_.front());
        pending_output_.pop_front();
    }
    return true;
}

void Ipu::start(u32 command) {
    command_ = command;
    command_sent_ = true;
    start_code_ = false;
    error_code_ = false;
    progress_ = 0;
    skipped_forward_ = false;
    busy_ = true;
    pump();
}

void Ipu::pump() {
    if (busy_ && run_command()) {
        finish();
    }
    if (busy_ && !pending_output_.empty()) {
        retry_later();
    }
}

bool Ipu::run_load_table(u8* table, u32 size) {
    if (!skipped_forward_) {
        stream_.skip(skip_bits_of(command_));
        skipped_forward_ = true;
    }

    while (progress_ < size) {
        if (!need_bits(8)) {
            return false;
        }
        table[progress_++] = static_cast<u8>(stream_.peek(8));
        stream_.skip(8);
    }
    return true;
}

void Ipu::emit(std::span<const std::byte> bytes) {
    for (std::size_t i = 0; i < bytes.size(); i += sizeof(u128)) {
        u128 quadword{};
        std::memcpy(&quadword, bytes.data() + i, sizeof(quadword));
        pending_output_.push_back(quadword);
    }
}

// Converts a macroblock from 4:2:0 YCbCr, following the manual's fixed point steps exactly.
void Ipu::convert_macroblock() {
    std::array<u8, macroblock_bytes> block;

    for (u8& byte : block) {
        byte = static_cast<u8>(stream_.peek(8));
        stream_.skip(8);
    }

    const u8* luma = block.data();
    const u8* blue = block.data() + luma_bytes;
    const u8* red = blue + chroma_size * chroma_size;

    const auto truncated = [](s32 value) { return value & ~csc_fraction_mask; };
    const auto to_byte = [](s32 value) { return clamped_byte((value + csc_half) >> csc_shift); };

    std::array<u32, luma_bytes> pixels;
    std::array<u16, luma_bytes> short_pixels;

    for (u32 y = 0; y < macroblock_size; ++y) {
        for (u32 x = 0; x < macroblock_size; ++x) {
            const u32 chroma = (y / 2) * chroma_size + x / 2;
            const s32 cb = blue[chroma] - 128;
            const s32 cr = red[chroma] - 128;
            const s32 light = truncated(csc_luma * std::max(luma[y * macroblock_size + x] - 16, 0));

            u32 r = to_byte(light + truncated(csc_cr_to_r * cr));
            u32 g = to_byte(light - truncated(csc_cb_to_g * cb) - truncated(csc_cr_to_g * cr));
            u32 b = to_byte(light + truncated(csc_cb_to_b * cb));
            u32 alpha = alpha_opaque;

            if (r < threshold0_ && g < threshold0_ && b < threshold0_) {
                r = g = b = alpha = 0;
            } else if (r < threshold1_ && g < threshold1_ && b < threshold1_) {
                alpha = alpha_translucent;
            }

            const u32 at = y * macroblock_size + x;

            pixels[at] = r | g << 8 | b << 16 | alpha << 24;
            short_pixels[at] = static_cast<u16>(r >> 3 | (g >> 3) << 5 | (b >> 3) << 10 |
                                                (alpha == alpha_opaque ? 0x8000 : 0));
        }
    }

    if ((command_ & csc_format_rgb16) != 0) {
        emit(std::as_bytes(std::span{short_pixels}));
    } else {
        emit(std::as_bytes(std::span{pixels}));
    }
}

bool Ipu::run_csc() {
    const u32 count = bits(command_, 10, 0);

    if ((command_ & csc_dither) != 0 && warned_(1)) {
        logging::warn("ipu", "dithering isn't modelled");
    }

    while (progress_ < count) {
        if (!flush_output() || !need_bits(macroblock_bytes * 8)) {
            return false;
        }
        convert_macroblock();
        ++progress_;
    }
    return flush_output();
}

// The macroblock's length isn't known in advance, so each try reads ahead, and only consumes its
// bits once the whole macroblock has decoded.
bool Ipu::run_bdec() {
    if (!skipped_forward_) {
        stream_.skip(skip_bits_of(command_));
        skipped_forward_ = true;

        if (bit(command_, bdec_reset_dc)) {
            const u32 precision =
                bits(control_, control_dc_precision_high, control_dc_precision_low);

            dc_predictors_.fill(128 << precision);
        }
    }
    if (!pending_output_.empty()) {
        return flush_output();
    }

    const IpuBlockSettings settings{
        .intra = bit(command_, bdec_intra),
        .field_dct = bit(command_, bdec_field_dct),
        .table_one = bit(control_, control_table_one),
        .alternate_scan = bit(control_, control_alternate_scan),
        .nonlinear_scale = bit(control_, control_nonlinear_scale),
        .mpeg1 = bit(control_, control_mpeg1),
        .quantiser_code = bits(command_, 20, 16),
        .dc_precision = bits(control_, control_dc_precision_high, control_dc_precision_low),
        .intra_matrix = intra_matrix_,
        .non_intra_matrix = non_intra_matrix_,
    };

    while (true) {
        if (const auto decoded = ipu_decode_macroblock(stream_, settings, dc_predictors_)) {
            stream_.skip(decoded->bits);
            dc_predictors_ = decoded->predictors;
            coded_blocks_ = decoded->coded_blocks;
            error_code_ = decoded->error;
            start_code_ = decoded->start_code;

            // A start code begins on a byte, after the zeros that pad the last macroblock.
            if (start_code_) {
                stream_.skip((8 - stream_.quadword_position() % 8) % 8);
            }
            if (!decoded->error) {
                emit(std::as_bytes(std::span{decoded->samples}));
            }
            return flush_output();
        }
        if (!need_bits(stream_.available() + IpuBitstream::quadword_bits)) {
            return false;
        }
    }
}

bool Ipu::run_command() {
    switch (static_cast<Command>(command_ >> 28)) {
    case Command::Bclr:
        stream_.clear();
        while (input.connected() && input.try_pop()) {
        }
        stream_.skip(bits(command_, 6, 0));
        return true;
    case Command::Fdec:
        if (!skipped_forward_) {
            stream_.skip(skip_bits_of(command_));
            skipped_forward_ = true;
        }
        if (!need_bits(top_bits)) {
            return false;
        }
        result_ = stream_.peek(top_bits);
        return true;
    case Command::Setiq:
        return bit(command_, 27) ? run_load_table(non_intra_matrix_.data(), 64)
                                 : run_load_table(intra_matrix_.data(), 64);
    case Command::Setvq: return run_load_table(vq_table_.data(), 32);
    case Command::Csc: return run_csc();
    case Command::Bdec: return run_bdec();
    case Command::Setth:
        threshold0_ = bits(command_, 8, 0);
        threshold1_ = bits(command_, 24, 16);
        return true;
    case Command::Idec:
    case Command::Vdec:
    case Command::Pack:
    default:
        if (warned_(command_ >> 28 << 8)) {
            logging::warn("ipu", "command {} isn't modelled", command_ >> 28);
        }
        return true;
    }
}

u64 Ipu::read_control() const {
    const u32 input_count = input.connected() ? static_cast<u32>(input.size()) : 0;

    return (control_ & control_writable) | (input_count & 0xF) |
           coded_blocks_ << control_coded_blocks_low | (error_code_ ? control_error_code : 0) |
           (start_code_ ? control_start_code : 0) | (busy_ ? control_busy : 0);
}

u64 Ipu::read_bit_pointer() const {
    const u32 pointer = stream_.quadword_position();
    const u32 held = (stream_.available() + pointer) / IpuBitstream::quadword_bits;
    const u32 input_count = input.connected() ? static_cast<u32>(input.size()) : 0;

    return pointer | (input_count & 0xF) << 8 | std::min<u32>(held, 2) << 16;
}

u64 Ipu::read_top() {
    if (busy_ || !need_bits(top_bits)) {
        return busy_bit;
    }
    return stream_.peek(top_bits);
}

u128 Ipu::read(u32 address, unsigned bytes) {
    u128 value{};

    if (address >= fifo_address) {
        if (warned_(address)) {
            logging::warn("ipu", "reading the output FIFO directly isn't modelled");
        }
        return value;
    }

    const u32 offset = address & page_mask;

    switch (offset & ~7u) {
    case reg_command:
        // Before the first command, the register shows the top of the stream.
        value.dwords[0] = command_sent_ ? result_ | (busy_ ? busy_bit : 0) : read_top();
        break;
    case reg_control: value.dwords[0] = read_control(); break;
    case reg_bit_pointer: value.dwords[0] = read_bit_pointer(); break;
    case reg_top: value.dwords[0] = read_top(); break;
    default:
        if (warned_(address)) {
            logging::warn("ipu", "unknown {}-byte register read at {:#010x}", bytes, address);
        }
        break;
    }

    if ((offset & 4) != 0) {
        value.dwords[0] >>= 32;
    }
    return value;
}

void Ipu::write(u32 address, unsigned bytes, u128 value) {
    if (address >= fifo_address) {
        if ((address & page_mask) == fifo_write_offset && fifo_output.connected() &&
            !fifo_output.try_push(value) && warned_(address)) {
            logging::warn("ipu", "input FIFO overflowed");
        }
        return;
    }

    switch (address & page_mask) {
    case reg_command: start(value.words[0]); break;
    case reg_control:
        if ((value.words[0] & control_reset) != 0) {
            reset();
        }
        control_ = value.words[0] & control_writable;
        break;
    default:
        if (warned_(address)) {
            logging::warn("ipu", "unknown {}-byte register write at {:#010x}", bytes, address);
        }
        break;
    }
}
