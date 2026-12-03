#include "ipu/ipu.h"

#include "common/bits.h"
#include "common/usage.h"
#include "ipu/ipu_tables.h"

#include <algorithm>
#include <bit>
#include <cstring>
#include <format>
#include <limits>
#include <optional>
#include <string>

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

// Both pixel commands and IDEC keep these options in the same bits.
constexpr u32 format_rgb16 = 1u << 27;
constexpr u32 dither_enable = 1u << 26;

constexpr u32 idec_sign_offset = 25;
constexpr u32 idec_decode_dct = 24;

constexpr u32 vq_entries = 16;

// Fields of IPU_CTRL.
constexpr u32 control_dc_precision_high = 17;
constexpr u32 control_dc_precision_low = 16;
constexpr u32 control_alternate_scan = 20;
constexpr u32 control_table_one = 21;
constexpr u32 control_nonlinear_scale = 22;
constexpr u32 control_mpeg1 = 23;
constexpr u32 control_picture_type_low = 24;
constexpr u32 control_picture_type_high = 26;

// How far a BDEC has got, in progress_.
constexpr u32 bdec_decoded = 1;
constexpr u32 bdec_looking = 2; // For a start code, after the macroblock
constexpr u32 bdec_failed = 3;  // At an error in the macroblock
constexpr u32 bdec_stuck = 4;   // At an error that leaves the IPU busy until it's reset
// After a macroblock whose blocks ran on into the next twice or more: sent, and its flags
// set, as any is, and the IPU busy ever after (experiments/2026-12-02/ipu-past/past.py). What
// it is doing isn't known, nor what more data would do; here it only waits.
constexpr u32 bdec_ran_on_looking = 5;
constexpr u32 bdec_ran_on = 6;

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

// In half steps, so that the matrix's fractions stay whole.
constexpr std::array<std::array<s32, 4>, 4> dither_matrix{{
    {-8, 0, -6, 2},
    {4, -4, 6, -2},
    {-5, 3, -7, 1},
    {7, -1, 5, -3},
}};

u16 to_rgb16(u32 pixel, u32 x, u32 y, bool dither) {
    const s32 offset = dither ? dither_matrix[y % 4][x % 4] : 0;
    const auto channel = [&](u32 shift) -> u32 {
        const s32 value = static_cast<s32>((pixel >> shift) & 0xFF);

        return clamped_byte((value * 2 + offset) >> 1) >> 3;
    };

    return static_cast<u16>(channel(0) | channel(8) << 5 | channel(16) << 10 |
                            ((pixel >> 24) == 0x40 ? 0x8000u : 0));
}

u32 skip_bits_of(u32 command) {
    return bits(command, 5, 0);
}

// For the census: a command, with the options of it and of IPU_CTRL that change what it does.
void note_command(u32 command, u32 control) {
    constexpr std::array<const char*, 16> names = {
        "BCLR", "IDEC",  "BDEC", "VDEC", "FDEC", "SETIQ", "SETVQ", "CSC",
        "PACK", "SETTH", "0xA",  "0xB",  "0xC",  "0xD",   "0xE",   "0xF",
    };
    constexpr u32 decoding_control = 0x00F30000; // MP1, QST, IVF, AS and DCP
    const u32 code = command >> 28;
    u32 options = 0;
    u32 settings = 0;

    switch (code) {
    case 1: // IDEC: OFM, DTE, SGN and DTD
        options = command & 0x0F000000;
        settings = control & decoding_control;
        break;
    case 2: // BDEC: MBI, DCR and DT
        options = command & 0x0E000000;
        settings = control & decoding_control;
        break;
    case 3: // VDEC: the table, and the picture type for macroblock types
        options = command & 0x0C000000;
        settings = control & (bits(command, 27, 26) == 1 ? 0x07800000 : 0x00800000);
        break;
    case 5: // SETIQ: which matrix
        options = command & 0x08000000;
        break;
    case 7: // CSC and PACK: OFM and DTE
    case 8: options = command & 0x0C000000; break;
    default: break;
    }

    usage::note("ipu.command", u64{(command & 0xF0000000) | options} << 32 | settings, [&] {
        std::string name = names[code];
        const auto flag = [&](bool set, const char* text) {
            if (set) {
                name += ' ';
                name += text;
            }
        };
        switch (code) {
        case 1:
            name += bit(command, 27) ? " RGB16" : " RGB32";
            flag(bit(command, 26), "dither");
            flag(bit(command, 25), "signed");
            flag(bit(command, 24), "DCT-type");
            break;
        case 2:
            name += bit(command, 27) ? " intra" : " non-intra";
            flag(bit(command, 26), "DC-reset");
            name += bit(command, 25) ? " field-DCT" : " frame-DCT";
            break;
        case 3:
            name += std::format(" table-{}", bits(command, 27, 26));
            if (bits(command, 27, 26) == 1) {
                name += std::format(" picture-type-{}", bits(control, 26, 24));
            }
            break;
        case 5: name += bit(command, 27) ? " non-intra" : " intra"; break;
        case 7:
        case 8:
            name += bit(command, 27) ? " RGB16" : (code == 7 ? " RGB32" : " indexed");
            flag(bit(command, 26), "dither");
            break;
        default: break;
        }
        if (code == 1 || code == 2 || (code == 3 && bit(control, 23))) {
            flag(bit(control, 23), "MPEG-1");
        }
        if (code == 1 || code == 2) {
            flag(bit(control, 22), "nonlinear-q");
            flag(bit(control, 21), "intra-VLC-table-1");
            flag(bit(control, 20), "alternate-scan");
            name += std::format(" DC-precision-{}", bits(control, 17, 16));
        }
        return name;
    });
}

// For the census: how a decode command ended.
void note_outcome(u32 code, bool error, bool start_code) {
    if (!error && !start_code) {
        return;
    }
    usage::note("ipu.outcome", u64{code} << 2 | u64{error} | u64{start_code} << 1, [&] {
        return std::format("{} {}",
                           code == 1   ? "IDEC"
                           : code == 2 ? "BDEC"
                                       : "VDEC",
                           error ? "error" : "start-code");
    });
}

} // namespace

Ipu::Ipu(Scheduler& scheduler)
    : scheduler_{scheduler}, retry_event_{scheduler.register_event("ipu.retry", [this](u32) {
          retry_scheduled_ = false;
          pump();
      })} {}

void Ipu::attach() {
    if (input.connected()) {
        input.set_on_data([this] { pump(); });
    }
}

// Emptied, the stream leaves one of its words showing in IPU_CMD and IPU_TOP, as a PS2's does.
void Ipu::empty_stream() {
    while (input.connected()) {
        const std::optional<u128> quadword = input.try_pop();
        if (!quadword) {
            break;
        }
        stream_.feed(*quadword);
    }
    if (const std::optional<u32> held = stream_.held_word()) {
        result_ = *held;
    }
    stream_.clear();
}

void Ipu::reset() {
    const bool was_busy = busy_;

    empty_stream();
    pending_output_.clear();
    busy_ = false;
    progress_ = 0;
    skipped_forward_ = false;
    start_code_ = false;
    error_code_ = false;
    coded_blocks_ = 0;

    if (was_busy && on_interrupt) {
        on_interrupt();
    }
}

void Ipu::finish() {
    // With 32 bits or fewer left of what it holds, a PS2 has the next quadword out of its input
    // already: 96 bits into the last of 8, the input is empty and the next 8 have come
    // (scripts/ipu-probe's chain-feed).
    if (stream_.available() <= top_bits && input.connected()) {
        if (const std::optional<u128> quadword = input.try_pop()) {
            stream_.feed(*quadword);
        }
    }
    busy_ = false;
    if (on_interrupt) {
        on_interrupt();
    }
}

void Ipu::retry_later() {
    if (!retry_scheduled_) {
        retry_scheduled_ = true;
        scheduler_.schedule(scheduler_.now() + retry_delay, retry_event_);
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
    note_command(command, control_);
    // Stuck after an error, a PS2's IPU runs nothing more: IPU_CTRL goes on reading busy with
    // ECD, and loses CBP to any command but a BCLR, which changes nothing at all.
    if (busy_ && progress_ == bdec_stuck && static_cast<Command>(command >> 28) != Command::Bclr) {
        coded_blocks_ = 0;
    }
    if (busy_ && progress_ == bdec_stuck) {
        return;
    }
    command_ = command;
    command_sent_ = true;
    start_code_ = false;
    error_code_ = false;
    // A PS2 clears CBP as any command starts, and BDEC and IDEC set it again (Gran Turismo 4's
    // FDECs and VDECs after a BDEC, replayed on a console).
    coded_blocks_ = 0;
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
    skip_forward();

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
std::array<u32, 256> Ipu::convert_to_rgb32(std::span<const u8, 384> macroblock, bool sign_offset) {
    const u8* luma = macroblock.data();
    const u8* blue = luma + luma_bytes;
    const u8* red = blue + chroma_size * chroma_size;

    // Each product keeps only its top fraction bit, cut toward zero, as a PS2 does.
    const auto truncated = [](s32 value) {
        return value >= 0 ? value & ~csc_fraction_mask : -(-value & ~csc_fraction_mask);
    };
    const auto to_byte = [](s32 value) { return clamped_byte((value + csc_half) >> csc_shift); };

    std::array<u32, luma_bytes> pixels;

    for (u32 y = 0; y < macroblock_size; ++y) {
        for (u32 x = 0; x < macroblock_size; ++x) {
            const u32 chroma = (y / 2) * chroma_size + x / 2;
            const s32 cb = blue[chroma] - 128;
            const s32 cr = red[chroma] - 128;
            const s32 light = truncated(csc_luma * (luma[y * macroblock_size + x] - 16));

            u32 r = to_byte(light + truncated(csc_cr_to_r * cr));
            u32 g = to_byte(light - truncated(csc_cb_to_g * cb) - truncated(csc_cr_to_g * cr));
            u32 b = to_byte(light + truncated(csc_cb_to_b * cb));
            u32 alpha = alpha_opaque;

            if (r < threshold0_ && g < threshold0_ && b < threshold0_) {
                r = g = b = alpha = 0;
            } else if (r < threshold1_ && g < threshold1_ && b < threshold1_) {
                alpha = alpha_translucent;
            }
            if (sign_offset) {
                r ^= 0x80;
                g ^= 0x80;
                b ^= 0x80;
            }

            pixels[y * macroblock_size + x] = r | g << 8 | b << 16 | alpha << 24;
        }
    }
    return pixels;
}

void Ipu::emit_pixels(const std::array<u32, 256>& pixels, bool as_rgb16, bool dither) {
    if (!as_rgb16) {
        emit(std::as_bytes(std::span{pixels}));
        return;
    }

    std::array<u16, luma_bytes> short_pixels;

    for (u32 i = 0; i < luma_bytes; ++i) {
        short_pixels[i] = to_rgb16(pixels[i], i % macroblock_size, i / macroblock_size, dither);
    }
    emit(std::as_bytes(std::span{short_pixels}));
}

// Each pixel becomes the nearest of 16 colours, in two 4-bit pixels to the byte.
void Ipu::emit_indexed(const std::array<u32, 256>& pixels, bool dither) {
    std::array<u8, luma_bytes / 2> indices{};

    for (u32 i = 0; i < luma_bytes; ++i) {
        const u16 pixel = to_rgb16(pixels[i], i % macroblock_size, i / macroblock_size, dither);
        u32 best = 0;
        s32 best_distance = std::numeric_limits<s32>::max();

        for (u32 entry = 0; entry < vq_entries; ++entry) {
            const u32 colour = vq_table_[entry * 2] | u32{vq_table_[entry * 2 + 1]} << 8;
            s32 distance = 0;

            for (u32 shift = 0; shift <= 10; shift += 5) {
                const s32 delta = static_cast<s32>((pixel >> shift) & 0x1F) -
                                  static_cast<s32>((colour >> shift) & 0x1F);
                distance += delta * delta;
            }
            if (distance < best_distance) {
                best_distance = distance;
                best = entry;
            }
        }
        indices[i / 2] |= static_cast<u8>(best << (i % 2 * 4));
    }
    emit(std::as_bytes(std::span{indices}));
}

bool Ipu::run_csc() {
    const u32 count = bits(command_, 10, 0);

    while (progress_ < count) {
        if (!flush_output() || !need_bits(macroblock_bytes * 8)) {
            return false;
        }

        std::array<u8, macroblock_bytes> block;

        for (u8& byte : block) {
            byte = static_cast<u8>(stream_.peek(8));
            stream_.skip(8);
        }
        emit_pixels(convert_to_rgb32(block, false), (command_ & format_rgb16) != 0,
                    (command_ & dither_enable) != 0);
        ++progress_;
    }
    return flush_output();
}

bool Ipu::run_pack() {
    const u32 count = bits(command_, 10, 0);

    while (progress_ < count) {
        if (!flush_output() || !need_bits(luma_bytes * 32)) {
            return false;
        }

        std::array<u32, luma_bytes> pixels;

        for (u32& pixel : pixels) {
            pixel = std::byteswap(stream_.peek(32));
            stream_.skip(32);
        }

        if ((command_ & format_rgb16) != 0) {
            emit_pixels(pixels, true, (command_ & dither_enable) != 0);
        } else {
            emit_indexed(pixels, (command_ & dither_enable) != 0);
        }
        ++progress_;
    }
    return flush_output();
}

// A PS2 skips within the 64 bits from the 32-bit word the stream is in, so a skip that would
// pass their end takes 32 bits fewer.
void Ipu::skip_forward() {
    if (!skipped_forward_) {
        const u32 skip = skip_bits_of(command_);
        stream_.skip(stream_.quadword_position() % 32 + skip >= 64 ? skip - 32 : skip);
        skipped_forward_ = true;
    }
}

void Ipu::reset_dc() {
    dc_predictors_.fill(128 << bits(control_, control_dc_precision_high, control_dc_precision_low));
}

IpuBlockSettings Ipu::block_settings() const {
    return {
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
}

// A slice ends at a start code or an error, and everything before that stays decoded.
bool Ipu::run_idec() {
    if (!skipped_forward_) {
        skip_forward();
        reset_dc();
        slice_quantiser_ = bits(command_, 20, 16);
        slice_ended_ = false;
    }

    while (true) {
        if (!flush_output()) {
            return false;
        }
        if (slice_ended_) {
            return true;
        }

        IpuBlockSettings settings = block_settings();
        settings.field_dct = false;
        settings.quantiser_code = slice_quantiser_;

        const auto decoded = ipu_decode_slice_macroblock(
            stream_, settings, dc_predictors_, progress_ == 0, bit(command_, idec_decode_dct));

        if (!decoded) {
            if (!need_bits(stream_.available() + IpuBitstream::quadword_bits)) {
                return false;
            }
            continue;
        }

        stream_.skip(decoded->bits);
        dc_predictors_ = decoded->predictors;
        slice_quantiser_ = decoded->quantiser_code;
        // An intra macroblock codes every block, and CBP shows it, as after BDEC.
        if (!decoded->error) {
            coded_blocks_ = decoded->coded_blocks;
        }
        error_code_ = decoded->error;
        start_code_ = decoded->start_code;
        slice_ended_ = decoded->error || decoded->start_code;
        note_outcome(1, decoded->error, decoded->start_code);
        ++progress_;

        if (start_code_) {
            stream_.skip((8 - stream_.quadword_position() % 8) % 8);
        }
        if (!decoded->error) {
            std::array<u8, macroblock_bytes> block;

            std::ranges::transform(decoded->samples, block.begin(),
                                   [](s16 sample) { return clamped_byte(sample); });
            emit_pixels(convert_to_rgb32(block, bit(command_, idec_sign_offset)),
                        (command_ & format_rgb16) != 0, (command_ & dither_enable) != 0);
        }
    }
}

// The manual asks for 32 bits to be there, whatever the code's length.
bool Ipu::run_vdec() {
    skip_forward();
    if (!need_bits(top_bits)) {
        return false;
    }

    const auto table = static_cast<IpuVdecTable>(bits(command_, 27, 26));
    const bool mpeg1 = bit(control_, control_mpeg1);
    const u32 picture_type = bits(control_, control_picture_type_high, control_picture_type_low);

    for (const IpuVdecCode& code : ipu_vdec_codes(table, picture_type)) {
        const u32 length = code.result >> 16;
        u32 pattern = 0;

        for (const char digit : code.bits) {
            pattern = pattern << 1 | (digit == '1' ? 1u : 0u);
        }

        if (stream_.peek(length) == pattern && (mpeg1 || !code.mpeg1_only)) {
            result_ = code.result;
            stream_.skip(length);
            return true;
        }
    }

    result_ = 0;
    error_code_ = true;
    note_outcome(3, true, false);
    return true;
}

// The macroblock's length isn't known in advance, so each try reads ahead, and only consumes its
// bits once the whole macroblock has decoded. Then what follows it decides whether a start code
// or an error is flagged, which may need more data still.
bool Ipu::run_bdec() {
    if (!skipped_forward_) {
        skip_forward();
        if (bit(command_, bdec_reset_dc)) {
            reset_dc();
        }
    }

    if (progress_ == 0) {
        std::optional<IpuDecoded> decoded;
        while (!(decoded = ipu_decode_macroblock(stream_, block_settings(), dc_predictors_))) {
            if (!need_bits(stream_.available() + IpuBitstream::quadword_bits)) {
                return false;
            }
        }
        stream_.skip(decoded->bits);
        dc_predictors_ = decoded->predictors;
        coded_blocks_ = decoded->coded_blocks;
        error_code_ = decoded->error;
        note_outcome(2, decoded->error, decoded->start_code);
        usage::note("ipu.macroblock",
                    u64{bit(command_, bdec_intra)} | u64{decoded->coded_blocks == 0} << 1 |
                        u64{decoded->coded_blocks == 0x3F} << 2,
                    [&] {
                        return std::format("BDEC {} {}",
                                           bit(command_, bdec_intra) ? "intra" : "non-intra",
                                           decoded->coded_blocks == 0      ? "no-blocks-coded"
                                           : decoded->coded_blocks == 0x3F ? "all-blocks-coded"
                                                                           : "some-blocks-coded");
                    });

        const std::span samples{decoded->samples};
        if (!decoded->error) {
            emit(std::as_bytes(samples));
        } else {
            emit(std::as_bytes(samples.first(decoded->samples_before_error)));
        }
        progress_ = decoded->error        ? bdec_failed
                    : decoded->start_code ? bdec_looking
                                          : bdec_decoded;
        // Some errors leave a PS2's IPU busy until it's reset (bdec-error-busy): those in the
        // third and fourth luma blocks, and one in the second when the first isn't coded, but
        // not one in the second of four coded. That's as far as it's measured, and this is a
        // fit to it, not a rule: any luma block's error but the first block's, or the second's
        // after a coded first.
        const bool first_coded = (decoded->coded_blocks & 0x20) != 0;
        if (decoded->error && decoded->error_block >= 1 && decoded->error_block < 4 &&
            !(decoded->error_block == 1 && first_coded)) {
            progress_ = bdec_stuck;
            logging::warn("ipu", "a BDEC error has left the IPU busy until it's reset");
        }
        if (!decoded->error && decoded->blocks_run_into >= 2) {
            progress_ = decoded->start_code ? bdec_ran_on_looking : bdec_ran_on;
            logging::warn("ipu", "a BDEC's blocks ran on twice, leaving the IPU busy");
        }
    }
    if (progress_ == bdec_stuck) {
        return false;
    }

    const bool flushed = flush_output();
    if (progress_ == bdec_looking || progress_ == bdec_ran_on_looking) {
        if (!find_start_code()) {
            return false;
        }
        progress_ = progress_ == bdec_looking ? bdec_decoded : bdec_ran_on;
    }
    if (progress_ == bdec_ran_on) {
        return false;
    }
    // Afterwards, IPU_CMD shows the stream where the macroblock left it.
    if (flushed && progress_ == bdec_decoded && stream_.available() >= top_bits) {
        result_ = stream_.peek(top_bits);
    }
    return flushed;
}

// After a macroblock with at least 8 zero bits after it, a PS2 moves to the next byte and past any
// zero bytes ahead of a start code. It flags the start code if one is there, and an error if
// anything else is, staying where that is. Zeros with no end keep it looking.
bool Ipu::find_start_code() {
    const u32 to_byte = (8 - stream_.quadword_position() % 8) % 8;
    if (to_byte != 0) {
        if (!need_bits(to_byte)) {
            return false;
        }
        stream_.skip(to_byte);
    }
    while (true) {
        if (!need_bits(top_bits)) {
            return false;
        }
        const u32 next = stream_.peek(top_bits);
        if ((next >> 8) == 1) {
            start_code_ = true;
            break;
        }
        if ((next >> 8) != 0) {
            error_code_ = true;
            break;
        }
        stream_.skip(8);
    }
    return true;
}

bool Ipu::run_command() {
    switch (static_cast<Command>(command_ >> 28)) {
    case Command::Bclr:
        empty_stream();
        stream_.skip(bits(command_, 6, 0));
        return true;
    case Command::Fdec:
        // With nothing in the stream a PS2's FDEC waits before it skips: BP stays where it
        // was (scripts/ipu-probe's chains, after a CALL that delivers nothing).
        if (!skipped_forward_ && !need_bits(1)) {
            return false;
        }
        skip_forward();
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
    case Command::Pack: return run_pack();
    case Command::Bdec: return run_bdec();
    case Command::Idec: return run_idec();
    case Command::Vdec: return run_vdec();
    case Command::Setth:
        threshold0_ = bits(command_, 8, 0);
        threshold1_ = bits(command_, 24, 16);
        return true;
    }
    return true;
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
        // With nothing to show, a PS2 shows what IPU_CMD does: the word an emptied stream
        // left, measured; after a command's result, it's a guess.
        return busy_bit | result_;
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
