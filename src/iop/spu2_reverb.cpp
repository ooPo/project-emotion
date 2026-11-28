#include "iop/spu2_reverb.h"

#include <algorithm>

namespace {

s32 clamped(s32 value) {
    return std::clamp(value, -0x8000, 0x7FFF);
}

s32 scaled(s32 sample, s32 coefficient) {
    return (sample * coefficient) >> 15;
}

// The filter that halves the rate; the one that doubles it again is twice it.
constexpr std::array<s32, 39> half_band = {-1,    0, 2,     0, -10,  0, 35,    0, -103,  0,
                                           266,   0, -616,  0, 1332, 0, -2960, 0, 10246, 16384,
                                           10246, 0, -2960, 0, 1332, 0, -616,  0, 266,   0,
                                           -103,  0, 35,    0, -10,  0, 2,     0, -1};

// The last 39 samples, up to and including `position`'s, through the filter.
s32 filtered(const std::array<s16, 64>& samples, u32 position, s32 scale) {
    s32 total = 0;
    for (u32 i = 0; i < half_band.size(); ++i) {
        total += samples[(position + 64 + 1 - half_band.size() + i) % 64] * half_band[i] * scale;
    }
    return clamped(total >> 15);
}

} // namespace

s32 SpuReverb::run(std::span<u16> ram, const Settings& settings, s32 input, bool right, u64 sample,
                   bool writes) {
    const Offsets& o = settings.offsets;
    const Coefficients& c = settings.coefficients;
    const u32 size = settings.end - settings.start + 1;
    const u64 cursor = (sample + 1) >> 1;

    const auto at = [&](u32 offset, s32 back = 0) -> u32 {
        const s64 place = static_cast<s64>((cursor + offset) % size) - back;
        return (settings.start + static_cast<u32>((place % size + size) % size)) & 0xFFFFF;
    };
    const auto read = [&](u32 address) { return s32{static_cast<s16>(ram[address])}; };

    const u32 same_src = at(right ? o.right_same_source : o.left_same_source);
    const u32 same_dst = at(right ? o.right_same : o.left_same);
    const u32 same_prv = at(right ? o.right_same : o.left_same, 1);
    const u32 diff_src = at(right ? o.left_diff_source : o.right_diff_source);
    const u32 diff_dst = at(right ? o.right_diff : o.left_diff);
    const u32 diff_prv = at(right ? o.right_diff : o.left_diff, 1);
    const u32 comb1 = at(right ? o.right_comb1 : o.left_comb1);
    const u32 comb2 = at(right ? o.right_comb2 : o.left_comb2);
    const u32 comb3 = at(right ? o.right_comb3 : o.left_comb3);
    const u32 comb4 = at(right ? o.right_comb4 : o.left_comb4);
    const u32 apf1_dst = at(right ? o.right_apf1 : o.left_apf1);
    const u32 apf1_src = at(right ? o.right_apf1 : o.left_apf1, static_cast<s32>(o.apf1_size));
    const u32 apf2_dst = at(right ? o.right_apf2 : o.left_apf2);
    const u32 apf2_src = at(right ? o.right_apf2 : o.left_apf2, static_cast<s32>(o.apf2_size));

    const s32 in = scaled(right ? c.input_right : c.input_left, input);
    const s32 same =
        scaled(c.reflection, in + scaled(c.wall, read(same_src)) - read(same_prv)) + read(same_prv);
    const s32 diff =
        scaled(c.reflection, in + scaled(c.wall, read(diff_src)) - read(diff_prv)) + read(diff_prv);
    s32 out = scaled(c.comb1, read(comb1)) + scaled(c.comb2, read(comb2)) +
              scaled(c.comb3, read(comb3)) + scaled(c.comb4, read(comb4));
    const s32 apf1 = out - scaled(c.apf1, read(apf1_src));
    out = read(apf1_src) + scaled(c.apf1, apf1);
    const s32 apf2 = out - scaled(c.apf2, read(apf2_src));
    out = read(apf2_src) + scaled(c.apf2, apf2);

    written_count_ = 0;
    if (writes) {
        ram[same_dst] = static_cast<u16>(clamped(same));
        ram[diff_dst] = static_cast<u16>(clamped(diff));
        ram[apf1_dst] = static_cast<u16>(clamped(apf1));
        ram[apf2_dst] = static_cast<u16>(clamped(apf2));
        written_ = {same_dst, diff_dst, apf1_dst, apf2_dst};
        written_count_ = 4;
    }
    return clamped(out);
}

SpuReverb::Stereo SpuReverb::step(std::span<u16> ram, const Settings& settings, Stereo input,
                                  u64 sample, bool writes) {
    if (settings.end <= settings.start) {
        return {};
    }

    // Each filter takes the last 39 samples, this one among them, and the right side runs on
    // even samples: PCSX2 leaves this one out and runs the left side on even samples, which a
    // PS2's output says is two samples late and the other way round.
    down_[0][position_] = static_cast<s16>(clamped(input.left));
    down_[1][position_] = static_cast<s16>(clamped(input.right));

    const bool right = (sample & 1) == 0;
    const s32 halved = filtered(down_[right], position_, 1);
    const s32 out = run(ram, settings, halved, right, sample, writes);

    up_[right][position_] = static_cast<s16>(out);
    up_[!right][position_] = 0;
    const Stereo result{filtered(up_[0], position_, 2), filtered(up_[1], position_, 2)};
    position_ = (position_ + 1) % history;
    return result;
}
