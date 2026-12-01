#include "common/ps2_float.h"

#include <bit>
#include <limits>

namespace ps2_float {

using namespace detail;
namespace {

// The largest integer whose square doesn't exceed `value`.
u64 integer_square_root(u64 value) {
    u64 root = 0;

    for (u64 bit = u64{1} << 62; bit != 0; bit >>= 2) {
        if (value >= root + bit) {
            value -= root + bit;
            root = (root >> 1) + bit;
        } else {
            root >>= 1;
        }
    }
    return root;
}

} // namespace

Result divide(u32 a, u32 b) {
    const u32 result_sign = sign(a) ^ sign(b);

    if (is_zero(b)) {
        return Result{
            .value = result_sign | maximum, .invalid = is_zero(a), .divide_by_zero = !is_zero(a)};
    }
    if (is_zero(a)) {
        return signed_zero(result_sign);
    }

    const u64 quotient = (u64{mantissa(a)} << 24) / mantissa(b);
    const bool whole = (quotient >> 24) != 0;
    const int result_exponent = static_cast<int>(exponent(a)) - static_cast<int>(exponent(b)) +
                                exponent_bias - (whole ? 0 : 1);

    return pack(result_sign, result_exponent, static_cast<u32>(quotient >> (whole ? 1 : 0)));
}

Result square_root(u32 value) {
    // The root of either zero is +0 on a PS2 (ps2autotests' cpu/ee_fpu/sqrt).
    if (is_zero(value)) {
        return signed_zero(0);
    }

    const int unbiased = static_cast<int>(exponent(value)) - exponent_bias;
    const bool odd = (unbiased & 1) != 0;
    const int halved = (unbiased - (odd ? 1 : 0)) / 2;

    const u64 scaled = u64{mantissa(value)} << (fraction_bits + (odd ? 1 : 0));

    Result result = pack(0, halved + exponent_bias, static_cast<u32>(integer_square_root(scaled)));
    result.invalid = sign(value) != 0;
    return result;
}

Result reciprocal_square_root(u32 a, u32 b) {
    // By zero the result is the largest number with the numerator's sign: the zero's own sign
    // doesn't count, as a PS2's RSQRT.S shows (ps2autotests' cpu/ee_fpu/sqrt).
    if (is_zero(b)) {
        return Result{
            .value = sign(a) | maximum, .invalid = is_zero(a), .divide_by_zero = !is_zero(a)};
    }

    Result result = divide(a, square_root(magnitude(b)).value);
    result.invalid = sign(b) != 0;
    return result;
}

u32 from_int(s32 value) {
    if (value == 0) {
        return 0;
    }

    const u32 result_sign = value < 0 ? sign_bit : 0;
    const u32 size = value < 0 ? -static_cast<u32>(value) : static_cast<u32>(value);
    const int top = std::bit_width(size) - 1;
    const u32 normal =
        top > fraction_bits ? size >> (top - fraction_bits) : size << (fraction_bits - top);

    return pack(result_sign, top + exponent_bias, normal).value;
}

s32 to_int(u32 value) {
    constexpr u32 largest_convertible = 0x9D;

    if (exponent(value) > largest_convertible) {
        return sign(value) != 0 ? std::numeric_limits<s32>::min() : std::numeric_limits<s32>::max();
    }

    const int unbiased = static_cast<int>(exponent(value)) - exponent_bias;
    if (unbiased < 0) {
        return 0;
    }

    const u64 size = unbiased > fraction_bits ? u64{mantissa(value)} << (unbiased - fraction_bits)
                                              : mantissa(value) >> (fraction_bits - unbiased);

    return sign(value) != 0 ? -static_cast<s32>(size) : static_cast<s32>(size);
}

namespace {

// Maps a value onto integers that sort the same way, with every zero at the same point.
s64 comparison_key(u32 value) {
    if (is_zero(value)) {
        return 0;
    }
    const s64 size = magnitude(value);
    return sign(value) != 0 ? -size : size;
}

} // namespace

bool equal(u32 a, u32 b) {
    return comparison_key(a) == comparison_key(b);
}

bool less(u32 a, u32 b) {
    return comparison_key(a) < comparison_key(b);
}

bool ordered_less(u32 a, u32 b) {
    const s64 x = sign(a) != 0 ? -s64{magnitude(a)} - 1 : s64{magnitude(a)};
    const s64 y = sign(b) != 0 ? -s64{magnitude(b)} - 1 : s64{magnitude(b)};
    return x < y;
}

} // namespace ps2_float
