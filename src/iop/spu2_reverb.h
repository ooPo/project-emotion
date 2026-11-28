#pragma once

#include "common/types.h"

#include <array>
#include <span>

// A core's reverb, which keeps its delay lines in a region of sound RAM and runs each side at
// half the output rate, right on even samples and left on odd ones, through 39-tap filters that
// halve the rate on the way in and double it on the way out. This is PCSX2's model, from the
// PlayStation's, held to a PS2 where docs/hardware/spu2-hardware.md says. The registers come
// straight from the PS1's SPU, so these fields use its names: "same" and "diff" are reflections off
// the same or the opposite side, "comb" taps those delay lines, and "apf" is a pair of all-pass
// filters. Offsets are in halfwords from a cursor moving around the region.
class SpuReverb {
public:
    struct Offsets {
        u32 apf1_size = 0;
        u32 apf2_size = 0;
        u32 left_same = 0;
        u32 right_same = 0;
        u32 left_comb1 = 0;
        u32 right_comb1 = 0;
        u32 left_comb2 = 0;
        u32 right_comb2 = 0;
        u32 left_same_source = 0;
        u32 right_same_source = 0;
        u32 left_diff = 0;
        u32 right_diff = 0;
        u32 left_comb3 = 0;
        u32 right_comb3 = 0;
        u32 left_comb4 = 0;
        u32 right_comb4 = 0;
        u32 left_diff_source = 0;
        u32 right_diff_source = 0;
        u32 left_apf1 = 0;
        u32 right_apf1 = 0;
        u32 left_apf2 = 0;
        u32 right_apf2 = 0;
    };

    struct Coefficients {
        s32 reflection = 0;
        s32 comb1 = 0;
        s32 comb2 = 0;
        s32 comb3 = 0;
        s32 comb4 = 0;
        s32 wall = 0;
        s32 apf1 = 0;
        s32 apf2 = 0;
        s32 input_left = 0;
        s32 input_right = 0;
    };

    struct Settings {
        u32 start = 0;
        u32 end = 0;
        Offsets offsets;
        Coefficients coefficients;
    };

    struct Stereo {
        s32 left = 0;
        s32 right = 0;
    };

    // Takes one output sample's worth of input, and returns one sample of reverb. `sample` is the
    // SPU2's count of output samples, which places the delay lines: their cursor moves on every
    // other sample. With `writes` off the reverb still runs and is heard, but leaves the work
    // area alone.
    Stereo step(std::span<u16> ram, const Settings& settings, Stereo input, u64 sample,
                bool writes);

    // Where the last step wrote the work area, which the IRQ address watches; its reads don't
    // raise it.
    std::span<const u32> written() const { return std::span(written_).first(written_count_); }

private:
    static constexpr u32 taps = 39;
    static constexpr u32 history = 64;

    s32 run(std::span<u16> ram, const Settings& settings, s32 input, bool right, u64 sample,
            bool writes);

    // The last inputs, for halving the rate, and the last outputs, for doubling it again.
    std::array<std::array<s16, history>, 2> down_{};
    std::array<std::array<s16, history>, 2> up_{};
    u32 position_ = 0;
    std::array<u32, 4> written_{};
    u32 written_count_ = 0;
};
