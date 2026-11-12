#include "iop/spu2_voice.h"

#include "common/bits.h"

#include <algorithm>
#include <cstdlib>

namespace {

constexpr u32 sound_ram_mask = 0xFFFFF;
constexpr u32 pitch_one = 0x1000;
constexpr u32 maximum_pitch = 0x3FFF;
constexpr u32 capped_pitch = 0x4000; // What a step past the maximum becomes

constexpr u8 flag_end = 1u << 0;
constexpr u8 flag_repeat = 1u << 1;
constexpr u8 flag_loop_start = 1u << 2;

constexpr u32 maximum_shift = 12;

// Prediction filter coefficients, in sixty-fourths.
constexpr std::array<std::array<s32, 2>, 5> filters{{
    {0, 0},
    {60, 0},
    {115, -52},
    {98, -55},
    {122, -60},
}};

// Rates near this shift change the level by one step every sample.
constexpr u32 neutral_shift = 11;
constexpr s32 exponential_slowdown_level = 0x6000;
constexpr s32 maximum_level = 0x7FFF;

// The 4-point Gaussian interpolation table, from psx-spx, which the SPU2's voices share with the
// PlayStation's SPU. Each sample's weight comes from four entries, 256 apart.
constexpr std::array<s16, 0x200> gauss = {{
    -0x001, -0x001, -0x001, -0x001, -0x001, -0x001, -0x001, -0x001, -0x001, -0x001, -0x001,
    -0x001, -0x001, -0x001, -0x001, -0x001, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
    0x0000, 0x0001, 0x0001, 0x0001, 0x0001, 0x0002, 0x0002, 0x0002, 0x0003, 0x0003, 0x0003,
    0x0004, 0x0004, 0x0005, 0x0005, 0x0006, 0x0007, 0x0007, 0x0008, 0x0009, 0x0009, 0x000A,
    0x000B, 0x000C, 0x000D, 0x000E, 0x000F, 0x0010, 0x0011, 0x0012, 0x0013, 0x0015, 0x0016,
    0x0018, 0x0019, 0x001B, 0x001C, 0x001E, 0x0020, 0x0021, 0x0023, 0x0025, 0x0027, 0x0029,
    0x002C, 0x002E, 0x0030, 0x0033, 0x0035, 0x0038, 0x003A, 0x003D, 0x0040, 0x0043, 0x0046,
    0x0049, 0x004D, 0x0050, 0x0054, 0x0057, 0x005B, 0x005F, 0x0063, 0x0067, 0x006B, 0x006F,
    0x0074, 0x0078, 0x007D, 0x0082, 0x0087, 0x008C, 0x0091, 0x0096, 0x009C, 0x00A1, 0x00A7,
    0x00AD, 0x00B3, 0x00BA, 0x00C0, 0x00C7, 0x00CD, 0x00D4, 0x00DB, 0x00E3, 0x00EA, 0x00F2,
    0x00FA, 0x0101, 0x010A, 0x0112, 0x011B, 0x0123, 0x012C, 0x0135, 0x013F, 0x0148, 0x0152,
    0x015C, 0x0166, 0x0171, 0x017B, 0x0186, 0x0191, 0x019C, 0x01A8, 0x01B4, 0x01C0, 0x01CC,
    0x01D9, 0x01E5, 0x01F2, 0x0200, 0x020D, 0x021B, 0x0229, 0x0237, 0x0246, 0x0255, 0x0264,
    0x0273, 0x0283, 0x0293, 0x02A3, 0x02B4, 0x02C4, 0x02D6, 0x02E7, 0x02F9, 0x030B, 0x031D,
    0x0330, 0x0343, 0x0356, 0x036A, 0x037E, 0x0392, 0x03A7, 0x03BC, 0x03D1, 0x03E7, 0x03FC,
    0x0413, 0x042A, 0x0441, 0x0458, 0x0470, 0x0488, 0x04A0, 0x04B9, 0x04D2, 0x04EC, 0x0506,
    0x0520, 0x053B, 0x0556, 0x0572, 0x058E, 0x05AA, 0x05C7, 0x05E4, 0x0601, 0x061F, 0x063E,
    0x065C, 0x067C, 0x069B, 0x06BB, 0x06DC, 0x06FD, 0x071E, 0x0740, 0x0762, 0x0784, 0x07A7,
    0x07CB, 0x07EF, 0x0813, 0x0838, 0x085D, 0x0883, 0x08A9, 0x08D0, 0x08F7, 0x091E, 0x0946,
    0x096F, 0x0998, 0x09C1, 0x09EB, 0x0A16, 0x0A40, 0x0A6C, 0x0A98, 0x0AC4, 0x0AF1, 0x0B1E,
    0x0B4C, 0x0B7A, 0x0BA9, 0x0BD8, 0x0C07, 0x0C38, 0x0C68, 0x0C99, 0x0CCB, 0x0CFD, 0x0D30,
    0x0D63, 0x0D97, 0x0DCB, 0x0E00, 0x0E35, 0x0E6B, 0x0EA1, 0x0ED7, 0x0F0F, 0x0F46, 0x0F7F,
    0x0FB7, 0x0FF1, 0x102A, 0x1065, 0x109F, 0x10DB, 0x1116, 0x1153, 0x118F, 0x11CD, 0x120B,
    0x1249, 0x1288, 0x12C7, 0x1307, 0x1347, 0x1388, 0x13C9, 0x140B, 0x144D, 0x1490, 0x14D4,
    0x1517, 0x155C, 0x15A0, 0x15E6, 0x162C, 0x1672, 0x16B9, 0x1700, 0x1747, 0x1790, 0x17D8,
    0x1821, 0x186B, 0x18B5, 0x1900, 0x194B, 0x1996, 0x19E2, 0x1A2E, 0x1A7B, 0x1AC8, 0x1B16,
    0x1B64, 0x1BB3, 0x1C02, 0x1C51, 0x1CA1, 0x1CF1, 0x1D42, 0x1D93, 0x1DE5, 0x1E37, 0x1E89,
    0x1EDC, 0x1F2F, 0x1F82, 0x1FD6, 0x202A, 0x207F, 0x20D4, 0x2129, 0x217F, 0x21D5, 0x222C,
    0x2282, 0x22DA, 0x2331, 0x2389, 0x23E1, 0x2439, 0x2492, 0x24EB, 0x2545, 0x259E, 0x25F8,
    0x2653, 0x26AD, 0x2708, 0x2763, 0x27BE, 0x281A, 0x2876, 0x28D2, 0x292E, 0x298B, 0x29E7,
    0x2A44, 0x2AA1, 0x2AFF, 0x2B5C, 0x2BBA, 0x2C18, 0x2C76, 0x2CD4, 0x2D33, 0x2D91, 0x2DF0,
    0x2E4F, 0x2EAE, 0x2F0D, 0x2F6C, 0x2FCC, 0x302B, 0x308B, 0x30EA, 0x314A, 0x31AA, 0x3209,
    0x3269, 0x32C9, 0x3329, 0x3389, 0x33E9, 0x3449, 0x34A9, 0x3509, 0x3569, 0x35C9, 0x3629,
    0x3689, 0x36E8, 0x3748, 0x37A8, 0x3807, 0x3867, 0x38C6, 0x3926, 0x3985, 0x39E4, 0x3A43,
    0x3AA2, 0x3B00, 0x3B5F, 0x3BBD, 0x3C1B, 0x3C79, 0x3CD7, 0x3D35, 0x3D92, 0x3DEF, 0x3E4C,
    0x3EA9, 0x3F05, 0x3F62, 0x3FBD, 0x4019, 0x4074, 0x40D0, 0x412A, 0x4185, 0x41DF, 0x4239,
    0x4292, 0x42EB, 0x4344, 0x439C, 0x43F4, 0x444C, 0x44A3, 0x44FA, 0x4550, 0x45A6, 0x45FC,
    0x4651, 0x46A6, 0x46FA, 0x474E, 0x47A1, 0x47F4, 0x4846, 0x4898, 0x48E9, 0x493A, 0x498A,
    0x49D9, 0x4A29, 0x4A77, 0x4AC5, 0x4B13, 0x4B5F, 0x4BAC, 0x4BF7, 0x4C42, 0x4C8D, 0x4CD7,
    0x4D20, 0x4D68, 0x4DB0, 0x4DF7, 0x4E3E, 0x4E84, 0x4EC9, 0x4F0E, 0x4F52, 0x4F95, 0x4FD7,
    0x5019, 0x505A, 0x509A, 0x50DA, 0x5118, 0x5156, 0x5194, 0x51D0, 0x520C, 0x5247, 0x5281,
    0x52BA, 0x52F3, 0x532A, 0x5361, 0x5397, 0x53CC, 0x5401, 0x5434, 0x5467, 0x5499, 0x54CA,
    0x54FA, 0x5529, 0x5558, 0x5585, 0x55B2, 0x55DE, 0x5609, 0x5632, 0x565B, 0x5684, 0x56AB,
    0x56D1, 0x56F6, 0x571B, 0x573E, 0x5761, 0x5782, 0x57A3, 0x57C3, 0x57E2, 0x57FF, 0x581C,
    0x5838, 0x5853, 0x586D, 0x5886, 0x589E, 0x58B5, 0x58CB, 0x58E0, 0x58F4, 0x5907, 0x5919,
    0x592A, 0x593A, 0x5949, 0x5958, 0x5965, 0x5971, 0x597C, 0x5986, 0x598F, 0x5997, 0x599E,
    0x59A4, 0x59A9, 0x59AD, 0x59B0, 0x59B2, 0x59B3,
}};

// The four samples weighted by where the voice is between them: `position` is the fraction past
// the newest but one, in 256ths. The products are summed before the shift, as measured.
s32 gaussian(const std::array<s32, 4>& recent, u32 position) {
    return (gauss[0x0FF - position] * recent[0] + gauss[0x1FF - position] * recent[1] +
            gauss[0x100 + position] * recent[2] + gauss[position] * recent[3]) >>
           15;
}

} // namespace

void spu_envelope_advance(s32& level, u32& wait, bool exponential, bool decrease, u32 shift,
                          s32 step, s32 least) {
    // An exponential increase slows to a quarter past 0x6000, as two more of shift: smaller steps
    // each sample at fast rates, measured on a PS2, rather than the same steps a quarter as often.
    if (exponential && !decrease && level > exponential_slowdown_level) {
        shift += 2;
    }
    const u32 cycles = 1u << (shift > neutral_shift ? shift - neutral_shift : 0);
    s32 change = step << (shift < neutral_shift ? neutral_shift - shift : 0);

    if (exponential && decrease) {
        change = (change * level) >> 15; // Rounding down, as a PS2 does
    }

    if (wait == spu_envelope_fresh) {
        wait = cycles - 1;
    }
    if (wait > 0) {
        --wait;
        return;
    }
    wait = cycles - 1;
    level = std::clamp(level + change, least, maximum_level);
}

s32 SpuSweep::step(u16 value) {
    if (!bit(value, 15)) {
        sweeping_ = false;
        volume_ = static_cast<s16>(static_cast<u16>(value << 1));
        return volume_;
    }
    if (!sweeping_) {
        sweeping_ = true;
        level_ = std::min(std::abs(volume_), maximum_level);
        wait_ = 0;
    }
    const bool decrease = bit(value, 13);
    const u32 rate = bits<u32>(value, 1, 0);
    const s32 step = decrease ? -8 + static_cast<s32>(rate) : 7 - static_cast<s32>(rate);
    spu_envelope_advance(level_, wait_, bit(value, 14), decrease, bits<u32>(value, 6, 2), step);
    volume_ = bit(value, 12) ? -level_ : level_;
    return volume_;
}

u32 SpuVoice::pitch_step(u16 pitch, std::optional<s32> modulator) {
    u32 step = pitch;
    if (modulator) {
        // psx-spx's formula, glitches above 0x7FFF included.
        const s32 factor = *modulator + 0x8000;
        step = static_cast<u32>((s32{static_cast<s16>(pitch)} * factor) >> 15) & 0xFFFF;
    }
    return step > maximum_pitch ? capped_pitch : step;
}

void SpuEnvelope::enter(Phase phase) {
    phase_ = phase;
    wait_ = spu_envelope_fresh;
}

void SpuEnvelope::key_on() {
    level_ = 0;
    enter(Phase::Attack);
}

void SpuEnvelope::key_off() {
    if (phase_ != Phase::Off) {
        enter(Phase::Release);
    }
}

void SpuEnvelope::silence() {
    phase_ = Phase::Off;
    level_ = 0;
}

void SpuEnvelope::step(u16 adsr1, u16 adsr2) {
    switch (phase_) {
    case Phase::Off: return;
    case Phase::Attack: {
        const u32 rate = bits<u32>(adsr1, 14, 8);

        advance(bit(adsr1, 15), false, rate >> 2, 7 - static_cast<s32>(rate & 3));
        if (level_ >= maximum) {
            enter(Phase::Decay);
        }
        return;
    }
    case Phase::Decay: {
        const s32 sustain_level = static_cast<s32>(bits<u32>(adsr1, 3, 0) + 1) * 0x800;

        advance(true, true, bits<u32>(adsr1, 7, 4), -8);
        if (level_ <= sustain_level) {
            enter(Phase::Sustain);
        }
        return;
    }
    case Phase::Sustain: {
        const u32 rate = bits<u32>(adsr2, 12, 6);
        const bool decrease = bit(adsr2, 14);
        const s32 step =
            decrease ? -8 + static_cast<s32>(rate & 3) : 7 - static_cast<s32>(rate & 3);

        advance(bit(adsr2, 15), decrease, rate >> 2, step);
        return;
    }
    case Phase::Release:
        // A step can overshoot below 0, and reads back so, until the next sample settles it.
        if (level_ <= 0) {
            level_ = 0;
            phase_ = Phase::Off;
            return;
        }
        advance(bit(adsr2, 5), true, bits<u32>(adsr2, 4, 0), -8, -0x8000);
        return;
    }
}

void SpuVoice::key_on(u32 start_address) {
    running_ = true;
    envelope_.silence();
    warming_ = 1;
    block_address_ = start_address & sound_ram_mask;
    queue_count_ = 0;
    later_count_ = 0;
    nibble_ = 0;
    consumed_ = 0;
    phase_ = 0;
    position_ = 0;
    decoded_ = 0;
    history_ = {};
    recent_ = {};
    mute_ = false;
}

void SpuVoice::read_header(std::span<const u16> ram, u32& loop_address, Step& step) {
    const u16 header = ram[block_address_];
    block_flags_ = static_cast<u8>(header >> 8);
    block_shift_ = static_cast<u8>(std::min<u32>(header & 0xF, maximum_shift));
    block_filter_ = static_cast<u8>(std::min<u32>(bits<u32>(header, 6, 4), filters.size() - 1));
    if ((block_flags_ & flag_loop_start) != 0) {
        loop_address = block_address_;
        step.loop_start = true;
    }
    fetch_address_ = (block_address_ + 1) & sound_ram_mask;
}

void SpuVoice::read_later(u32 address) {
    if (later_count_ < later_.size()) {
        later_[later_count_++] = address;
    }
}

// Fetches the next halfword. Past a block's last, it handles the block's flags at once, and
// reads the next block's header. What NAX moves to is read a sample later.
void SpuVoice::fetch(std::span<const u16> ram, u32& loop_address, Step& step) {
    if (queue_count_ < queue_.size()) {
        queue_[queue_count_++] = {ram[fetch_address_], block_shift_, block_filter_};
    }
    fetch_address_ = (fetch_address_ + 1) & sound_ram_mask;
    if (fetch_address_ != ((block_address_ + block_halfwords) & sound_ram_mask)) {
        read_later(fetch_address_);
        return;
    }
    if ((block_flags_ & flag_end) != 0) {
        step.reached_end = true;
        mute_ = (block_flags_ & flag_repeat) == 0;
        step.muted = mute_;
        block_address_ = loop_address & sound_ram_mask;
    } else {
        block_address_ = (block_address_ + block_halfwords) & sound_ram_mask;
    }
    read_header(ram, loop_address, step);
    read_later(block_address_);
    read_later(fetch_address_);
}

SpuVoice::Step SpuVoice::step(std::span<const u16> ram, u32 pitch, u16 adsr1, u16 adsr2,
                              u32& loop_address, std::optional<s32> noise) {
    Step result;
    if (!running_) {
        return result;
    }
    for (u32 i = 0; i < later_count_; ++i) {
        result.reads[result.read_count++] = later_[i];
    }
    later_count_ = 0;

    // Keyed on, the voice reads the block's header and a halfword on the first sample, one more
    // on each of the third to fifth, starts its envelope on the sixth, and decodes from the
    // seventh.
    if (warming_ != 0) {
        const u32 stage = warming_++;
        if (stage == 1) {
            // Keyed on, the header and the first halfword are read at once.
            read_header(ram, loop_address, result);
            result.reads[result.read_count++] = block_address_;
            result.reads[result.read_count++] = fetch_address_;
        }
        if (stage == 1 || stage == 3 || stage == 4 || stage == 5) {
            fetch(ram, loop_address, result);
        }
        if (stage < 6) {
            return result;
        }
        warming_ = 0;
        envelope_.key_on();
        position_ = 3 * pitch_one;
    } else {
        if (mute_) {
            mute_ = false;
            envelope_.silence();
        }

        // The fetching passes a halfword each four samples, and fetches the next.
        phase_ += pitch;
        while (phase_ >= pitch_one) {
            phase_ -= pitch_one;
            ++consumed_;
            if (++nibble_ == 4) {
                nibble_ = 0;
                for (u32 i = 1; i < queue_count_; ++i) {
                    queue_[i - 1] = queue_[i];
                }
                queue_count_ = queue_count_ > 0 ? queue_count_ - 1 : 0;
                fetch(ram, loop_address, result);
            }
        }
    }

    // What's heard: the samples up to the position decoded, and the four latest interpolated.
    position_ += pitch;
    while (decoded_ <= (position_ >> 12)) {
        decode_sample();
    }

    envelope_.step(adsr1, adsr2);

    const s32 sample = noise ? *noise : gaussian(recent_, (position_ >> 4) & 0xFF);
    result.sample = (sample * envelope_.level()) >> 15;
    return result;
}

// The next sample, from the fetched halfwords, which run ahead of it.
void SpuVoice::decode_sample() {
    const u32 ahead = decoded_ - (consumed_ - nibble_);
    s32 sample = 0;
    if (ahead / 4 < queue_count_) {
        const Fetched& word = queue_[ahead / 4];
        const u16 nibble = (word.data >> (ahead % 4 * 4)) & 0xF;
        const auto& filter = filters[word.filter];
        const s32 raw = static_cast<s16>(static_cast<u16>(nibble << 12)) >> word.shift;
        const s32 predicted = (history_[0] * filter[0] + history_[1] * filter[1]) >> 6;
        sample = std::clamp(raw + predicted, -0x8000, 0x7FFF);
    }
    history_[1] = history_[0];
    history_[0] = sample;
    recent_ = {recent_[1], recent_[2], recent_[3], sample};
    ++decoded_;
}
