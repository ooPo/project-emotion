#include "iop/spu2_voice.h"

#include "common/bits.h"

#include <algorithm>

namespace {

constexpr u32 sound_ram_mask = 0xFFFFF;
constexpr u32 pitch_one = 0x1000;
constexpr u32 maximum_pitch = 0x3FFF;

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

} // namespace

void SpuEnvelope::key_on() {
    phase_ = Phase::Attack;
    level_ = 0;
    wait_ = 0;
}

void SpuEnvelope::key_off() {
    if (phase_ != Phase::Off) {
        phase_ = Phase::Release;
        wait_ = 0;
    }
}

void SpuEnvelope::silence() {
    phase_ = Phase::Off;
    level_ = 0;
}

// A higher shift waits longer between steps, and a lower one takes bigger steps. Exponential
// attacks slow down near the top, and exponential decreases are proportional to the level.
void SpuEnvelope::advance(bool exponential, bool decrease, u32 shift, s32 step) {
    if (wait_ > 0) {
        --wait_;
        return;
    }

    u32 cycles = 1u << (shift > neutral_shift ? shift - neutral_shift : 0);
    s32 change = step << (shift < neutral_shift ? neutral_shift - shift : 0);

    if (exponential && !decrease && level_ > exponential_slowdown_level) {
        cycles *= 4;
    }
    if (exponential && decrease) {
        change = change * level_ / (maximum + 1);
    }

    wait_ = cycles - 1;
    level_ = std::clamp(level_ + change, 0, maximum);
}

void SpuEnvelope::step(u16 adsr1, u16 adsr2) {
    switch (phase_) {
    case Phase::Off: return;
    case Phase::Attack: {
        const u32 rate = bits<u32>(adsr1, 14, 8);

        advance(bit(adsr1, 15), false, rate >> 2, 7 - static_cast<s32>(rate & 3));
        if (level_ >= maximum) {
            phase_ = Phase::Decay;
            wait_ = 0;
        }
        return;
    }
    case Phase::Decay: {
        const s32 sustain_level = static_cast<s32>(bits<u32>(adsr1, 3, 0) + 1) * 0x800;

        advance(true, true, bits<u32>(adsr1, 7, 4), -8);
        if (level_ <= sustain_level) {
            phase_ = Phase::Sustain;
            wait_ = 0;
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
        advance(bit(adsr2, 5), true, bits<u32>(adsr2, 4, 0), -8);
        if (level_ == 0) {
            phase_ = Phase::Off;
        }
        return;
    }
}

void SpuVoice::key_on(u32 start_address) {
    envelope_.key_on();
    address_ = start_address & sound_ram_mask;
    history_ = {};
    needs_first_block_ = true;
    phase_ = 0;
    previous_ = 0;
    current_ = 0;
    stop_after_block_ = false;
    repeat_after_block_ = false;
}

void SpuVoice::fetch_block(std::span<const u16> ram, u32& loop_address, Step& step) {
    const u16 header = ram[address_];
    const u8 flags = static_cast<u8>(header >> 8);
    const u32 shift = std::min<u32>(header & 0xF, maximum_shift);
    const auto& filter =
        filters[std::min<std::size_t>(bits<u32>(header, 6, 4), filters.size() - 1)];

    for (u32 i = 0; i < samples_per_block; ++i) {
        const u16 word = ram[(address_ + 1 + i / 4) & sound_ram_mask];
        const u16 nibble = (word >> (i % 4 * 4)) & 0xF;
        const s32 raw = static_cast<s16>(static_cast<u16>(nibble << 12)) >> shift;
        const s32 predicted = (history_[0] * filter[0] + history_[1] * filter[1]) / 64;
        const s32 sample = std::clamp(raw + predicted, -0x8000, 0x7FFF);

        decoded_[i] = sample;
        history_[1] = history_[0];
        history_[0] = sample;
    }

    if ((flags & flag_loop_start) != 0) {
        loop_address = address_;
    }

    step.fetched = true;
    stop_after_block_ = (flags & flag_end) != 0 && (flags & flag_repeat) == 0;
    repeat_after_block_ = (flags & flag_end) != 0 && (flags & flag_repeat) != 0;
    next_sample_ = 0;
}

SpuVoice::Step SpuVoice::step(std::span<const u16> ram, u16 pitch, u16 adsr1, u16 adsr2,
                              u32& loop_address) {
    Step result;

    if (needs_first_block_) {
        needs_first_block_ = false;
        fetch_block(ram, loop_address, result);
    }

    phase_ += std::min<u32>(pitch, maximum_pitch);
    while (phase_ >= pitch_one) {
        phase_ -= pitch_one;
        previous_ = current_;

        if (next_sample_ == samples_per_block) {
            result.reached_end = stop_after_block_ || repeat_after_block_;
            if (stop_after_block_) {
                envelope_.silence();
                result.sample = 0;
                return result;
            }
            address_ =
                repeat_after_block_ ? loop_address : (address_ + block_halfwords) & sound_ram_mask;
            fetch_block(ram, loop_address, result);
        }
        current_ = decoded_[next_sample_++];
    }

    envelope_.step(adsr1, adsr2);

    const s32 interpolated =
        previous_ + (current_ - previous_) * static_cast<s32>(phase_) / static_cast<s32>(pitch_one);

    result.sample = interpolated * envelope_.level() / (SpuEnvelope::maximum + 1);
    return result;
}
