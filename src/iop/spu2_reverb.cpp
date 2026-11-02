#include "iop/spu2_reverb.h"

#include <algorithm>

namespace {

s32 clamped(s32 value) {
    return std::clamp(value, -0x8000, 0x7FFF);
}

s32 scaled(s32 sample, s32 coefficient) {
    return (sample * coefficient) >> 15;
}

// The delay lines, addressed relative to the cursor, wrapping within the work area.
class WorkArea {
public:
    WorkArea(std::span<u16> ram, const SpuReverb::Settings& settings, u32 cursor)
        : ram_{ram}, start_{settings.start}, size_{settings.end - settings.start + 1},
          cursor_{cursor} {}

    s32 read(u32 offset, u32 back = 0) const {
        return static_cast<s16>(ram_[address(offset, back)]);
    }

    void write(u32 offset, s32 value) {
        ram_[address(offset, 0)] = static_cast<u16>(clamped(value));
    }

private:
    std::size_t address(u32 offset, u32 back) const {
        return start_ + (cursor_ + offset + size_ - back % size_) % size_;
    }

    std::span<u16> ram_;
    u32 start_;
    u32 size_;
    u32 cursor_;
};

// One side's reflection: mixes in the input and what came back, smoothing against the last value.
void reflect(WorkArea& area, u32 destination, u32 source, s32 input, s32 wall, s32 reflection) {
    const s32 last = area.read(destination, 1);
    const s32 fed_back = input + scaled(area.read(source), wall) - last;

    area.write(destination, scaled(clamped(fed_back), reflection) + last);
}

s32 all_pass(WorkArea& area, u32 address, u32 size, s32 coefficient, s32 input) {
    const s32 delayed = area.read(address, size);
    const s32 mixed = clamped(input - scaled(delayed, coefficient));

    area.write(address, mixed);
    return clamped(scaled(mixed, coefficient) + delayed);
}

} // namespace

SpuReverb::Stereo SpuReverb::run(std::span<u16> ram, const Settings& settings, Stereo input) {
    const Offsets& o = settings.offsets;
    const Coefficients& c = settings.coefficients;
    WorkArea area{ram, settings, cursor_};

    const s32 left_in = scaled(input.left, c.input_left);
    const s32 right_in = scaled(input.right, c.input_right);

    reflect(area, o.left_same, o.left_same_source, left_in, c.wall, c.reflection);
    reflect(area, o.right_same, o.right_same_source, right_in, c.wall, c.reflection);
    reflect(area, o.left_diff, o.right_diff_source, left_in, c.wall, c.reflection);
    reflect(area, o.right_diff, o.left_diff_source, right_in, c.wall, c.reflection);

    const s32 left_comb =
        scaled(area.read(o.left_comb1), c.comb1) + scaled(area.read(o.left_comb2), c.comb2) +
        scaled(area.read(o.left_comb3), c.comb3) + scaled(area.read(o.left_comb4), c.comb4);
    const s32 right_comb =
        scaled(area.read(o.right_comb1), c.comb1) + scaled(area.read(o.right_comb2), c.comb2) +
        scaled(area.read(o.right_comb3), c.comb3) + scaled(area.read(o.right_comb4), c.comb4);

    const s32 left_apf1 = all_pass(area, o.left_apf1, o.apf1_size, c.apf1, clamped(left_comb));
    const s32 right_apf1 = all_pass(area, o.right_apf1, o.apf1_size, c.apf1, clamped(right_comb));

    Stereo output{all_pass(area, o.left_apf2, o.apf2_size, c.apf2, left_apf1),
                  all_pass(area, o.right_apf2, o.apf2_size, c.apf2, right_apf1)};

    cursor_ = (cursor_ + 1) % (settings.end - settings.start + 1);
    return output;
}

// Half-rate input is averaged, and half-rate output is smoothed by averaging on the way back up.
SpuReverb::Stereo SpuReverb::step(std::span<u16> ram, const Settings& settings, Stereo input) {
    if (settings.end <= settings.start) {
        return {};
    }

    odd_sample_ = !odd_sample_;
    if (odd_sample_) {
        held_input_ = input;
        return {(previous_output_.left + output_.left) / 2,
                (previous_output_.right + output_.right) / 2};
    }

    previous_output_ = output_;
    output_ = run(ram, settings,
                  {(held_input_.left + input.left) / 2, (held_input_.right + input.right) / 2});
    return output_;
}
