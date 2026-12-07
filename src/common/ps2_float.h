#pragma once

#include "common/types.h"

#include <bit>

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

// The helpers and the three commonest operations are here, so that they inline into the loops
// that run them for every lane of every vector instruction.
namespace detail {

constexpr int exponent_bias = 127;
constexpr int largest_exponent = 255;
constexpr int fraction_bits = 23;
constexpr u32 fraction_mask = 0x007FFFFF;
constexpr u32 hidden_bit = 0x00800000;

constexpr u32 mantissa(u32 value) {
    return (value & fraction_mask) | hidden_bit;
}

constexpr u32 magnitude(u32 value) {
    return value & ~sign_bit;
}

// Packs a result, clamping an exponent that left the representable range. What's left below
// it differs: a product is a signed zero, and a sum keeps its fraction under an exponent of 0,
// which is still zero to everything that reads it as a number.
inline Result pack(u32 result_sign, int result_exponent, u32 normal_mantissa,
                   bool fraction_kept_below = false) {
    Result result;
    result.exponent = result_exponent;

    if (result_exponent > largest_exponent) {
        result.value = result_sign | maximum;
        result.overflow = true;
    } else if (result_exponent < 1) {
        result.value = result_sign | (fraction_kept_below ? normal_mantissa & fraction_mask : 0);
        result.underflow = true;
    } else {
        result.value = result_sign | (static_cast<u32>(result_exponent) << fraction_bits) |
                       (normal_mantissa & fraction_mask);
    }
    return result;
}

inline Result signed_zero(u32 result_sign) {
    return Result{.value = result_sign};
}

inline Result operand(u32 value) {
    return Result{.value = value, .exponent = static_cast<int>(exponent(value))};
}

} // namespace detail

// The smaller operand is aligned with one guard bit, and bits shifted past that are lost: the
// manual only says the guard, round and sticky bits aren't used for rounding, and our console
// agrees with this over 20,000 sums at every alignment (docs/hardware/ee-hardware.md). A sum
// that underflows keeps its normalised fraction, in the FPU and in the vector units alike.
[[gnu::always_inline]] inline Result add(u32 a, u32 b) {
    if (is_zero(a) && is_zero(b)) {
        return detail::signed_zero(sign(a) & sign(b));
    }
    if (is_zero(b)) {
        return detail::operand(a);
    }
    if (is_zero(a)) {
        return detail::operand(b);
    }

    constexpr int guard_bits = 1;
    constexpr int dropped_at = 25;

    const u32 larger = exponent(a) >= exponent(b) ? a : b;
    const u32 smaller = exponent(a) >= exponent(b) ? b : a;
    const int shift = static_cast<int>(exponent(larger) - exponent(smaller));

    const u32 kept = detail::mantissa(larger) << guard_bits;
    const u32 aligned =
        shift >= dropped_at ? 0 : (detail::mantissa(smaller) << guard_bits) >> shift;

    int result_exponent = static_cast<int>(exponent(larger));
    u32 result_sign = sign(larger);
    u32 sum = 0;

    if (sign(a) == sign(b)) {
        sum = kept + aligned;
    } else if (kept >= aligned) {
        sum = kept - aligned;
    } else {
        sum = aligned - kept;
        result_sign = sign(smaller);
    }

    if (sum == 0) {
        return detail::signed_zero(0);
    }

    constexpr int normal_bit = detail::fraction_bits + guard_bits;

    const int excess = std::bit_width(sum) - 1 - normal_bit;
    sum = excess > 0 ? sum >> excess : sum << -excess;
    result_exponent += excess;

    return detail::pack(result_sign, result_exponent, sum >> guard_bits, true);
}

inline Result subtract(u32 a, u32 b) {
    return add(a, b ^ sign_bit);
}

// A PS2's multiplier doesn't form the whole product: it's a Booth multiplier, radix 4 over the
// second operand, whose rows lose their columns below the twelfth. This is what the rows lose
// between them, of the 48-bit product of two mantissas, by the nearest model found
// (docs/hardware/ee-hardware.md, "MUL.S isn't the exact product cut short"): a fit, right for
// 99.5% of 1.0 * x, where the exact product is right for 1%, and not the multiplier's whole
// rule. It's under multiplier_most_lost, so it shows only where the product's low bits are.
inline constexpr u32 multiplier_most_lost = 6 * 4096 + (1u << 14);
u32 multiplier_loss(u32 mantissa_a, u32 mantissa_b);

[[gnu::always_inline]] inline Result multiply(u32 a, u32 b) {
    const u32 result_sign = sign(a) ^ sign(b);

    if (is_zero(a) || is_zero(b)) {
        return detail::signed_zero(result_sign);
    }

    u64 product = u64{detail::mantissa(a)} * u64{detail::mantissa(b)};
    if ((product & 0x7FFFFF) < multiplier_most_lost) [[unlikely]] {
        product -= multiplier_loss(detail::mantissa(a), detail::mantissa(b));
    }
    const bool carried = (product >> 47) != 0;
    const int result_exponent = static_cast<int>(exponent(a)) + static_cast<int>(exponent(b)) -
                                detail::exponent_bias + (carried ? 1 : 0);

    return detail::pack(result_sign, result_exponent,
                        static_cast<u32>(product >> (carried ? 24 : 23)));
}

// How a quotient's or a root's last place is settled. A console's divider steps to it, 24 steps
// that give the result cut to 24 bits or one more (ps2_float.cpp, console_quotient). Stepping
// costs some twenty times the division, so where the last place may differ, as it may in the
// playable emulator's vector units (docs/layers.md, "Fast floats"), the result is cut.
enum class Divider { Console, Cut };

Result divide(u32 a, u32 b, Divider divider = Divider::Console);
Result square_root(u32 value, Divider divider = Divider::Console);
Result reciprocal_square_root(u32 a, u32 b, Divider divider = Divider::Console);

u32 from_int(s32 value);
s32 to_int(u32 value);

// Comparisons treat +0 and -0 as equal.
bool equal(u32 a, u32 b);
bool less(u32 a, u32 b);

// Orders raw bits, so that -0 sorts below +0 as the manual's MAX and MIN tables require.
bool ordered_less(u32 a, u32 b);

} // namespace ps2_float
