#pragma once

#include "common/types.h"

#include <span>

// A core's reverb, which runs at half the output rate and keeps its delay lines in a region of
// sound RAM. The registers come straight from the PS1's SPU, so these fields use its names: "same"
// and "diff" are reflections off the same or the opposite side, "comb" taps those delay lines, and
// "apf" is a pair of all-pass filters. Offsets are in halfwords from a cursor moving around the
// region.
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

    // Takes one output sample's worth of input, and returns one sample of reverb.
    Stereo step(std::span<u16> ram, const Settings& settings, Stereo input);

private:
    Stereo run(std::span<u16> ram, const Settings& settings, Stereo input);

    u32 cursor_ = 0;
    bool odd_sample_ = false;
    Stereo held_input_;
    Stereo previous_output_;
    Stereo output_;
};
