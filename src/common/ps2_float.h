#pragma once

#include "common/types.h"

// PS2 floating point, shared by the EE FPU and the vector units. Values have the IEEE 754 layout
// but not its rules: there's no NaN or infinity, an exponent of 255 is an ordinary number, an
// exponent of 0 is zero whatever its fraction, and results round toward zero. The arithmetic works
// on raw bits, so it can't depend on the host's rounding.
namespace ps2_float {

inline constexpr u32 sign_bit = 0x80000000;
inline constexpr u32 maximum = 0x7FFFFFFF; // Fmax

struct Result {
    u32 value = 0;
    int exponent = 0; // Before clamping, so it can pass 255 or fall below 1
    bool overflow = false;
    bool underflow = false;
    bool invalid = false;
    bool divide_by_zero = false;
};

constexpr u32 sign(u32 value) {
    return value & sign_bit;
}

constexpr u32 exponent(u32 value) {
    return (value >> 23) & 0xFF;
}

constexpr bool is_zero(u32 value) {
    return exponent(value) == 0;
}

Result add(u32 a, u32 b);
Result subtract(u32 a, u32 b);
Result multiply(u32 a, u32 b);
Result divide(u32 a, u32 b);
Result square_root(u32 value);
Result reciprocal_square_root(u32 a, u32 b);

u32 from_int(s32 value);
s32 to_int(u32 value);

// Comparisons treat +0 and -0 as equal.
bool equal(u32 a, u32 b);
bool less(u32 a, u32 b);

// Orders raw bits, so that -0 sorts below +0 as the manual's MAX and MIN tables require.
bool ordered_less(u32 a, u32 b);

} // namespace ps2_float
