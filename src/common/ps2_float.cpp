#include "common/ps2_float.h"

#include <array>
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

// A PS2's divider doesn't cut its quotient: it gives the quotient cut to 24 bits or one more,
// and which is settled by how it steps (docs/hardware/vu-hardware.md, "The divider"). What's
// measured of it: the first subtraction is exact, then it takes a digit of -1, 0 or 1 a step,
// keeping the remainder as two words, a sum and a carry, and never puts the last digit right.
// The digit goes by the top six bits of each word. The rule here, +1 from 3/4 and -1 below
// -3/4 on the two cuts' sum, is the measured one; the entries below are where a table fitted
// to 200,000 of a console's quotients differs from it. That table gives 97 to 99 of 100 of
// a console's quotients, not all: it's a fit, to be replaced by the rule when that's found
// (experiments/2026-12-02/divider, emit.py writes this list).
constexpr u16 divider_fitted[] = {
    6,     225,   229,   277,   481,   526,   1000,  1004,  1026,  1030,  1240,  1244,  1282,
    1492,  1496,  1500,  1744,  1748,  1752,  1756,  1996,  2000,  2004,  2008,  2290,  2294,
    2546,  3004,  3020,  3053,  3256,  3260,  3302,  3508,  3512,  3554,  3760,  3764,  4012,
    4016,  4306,  4310,  4562,  5069,  5314,  5318,  5345,  5570,  6322,  6326,  6578,  6597,
    7052,  7085,  7330,  7334,  7586,  7613,  8289,  8293,  8334,  8545,  9068,  9101,  9304,
    9308,  9346,  9350,  9556,  9560,  9564,  9602,  9808,  9812,  9816,  9820,  10060, 10064,
    10068, 10072, 10305, 10309, 10354, 10561, 10862, 11080, 11084, 11320, 11324, 11572, 11580,
    11824, 11828, 11832, 11836, 12076, 12080, 12084, 12328, 12580, 12832, 13100, 13133, 13336,
    13340, 13378, 13382, 13588, 13592, 13596, 13634, 13840, 13844, 13848, 13852, 14092, 14096,
    14100, 14104, 14108, 14341, 14386, 14390, 14593, 14642, 15116, 15149, 15394, 15398, 15650,
};

constexpr auto divider_digits = [] {
    std::array<s8, 4096> digits{};
    for (u32 i = 0; i < digits.size(); ++i) {
        s32 sum = static_cast<s32>(((i >> 6) + (i & 63)) & 63);
        sum -= sum >= 32 ? 64 : 0;
        digits[i] = sum >= 6 ? 1 : sum < -6 ? -1 : 0;
    }
    for (const u16 entry : divider_fitted) {
        digits[entry >> 2] = static_cast<s8>((entry & 3) - 1);
    }
    return digits;
}();

// The quotient of two mantissas (each with its top bit, bit 23) as a PS2's divider leaves it:
// 24 bits, or 25 when the numerator isn't the lesser.
u32 console_quotient(u32 numerator, u32 denominator) {
    const u64 exact = (u64{numerator} << 24) / denominator;
    if ((u64{numerator} << 24) % denominator == 0) {
        return static_cast<u32>(exact); // An exact quotient is given exactly
    }
    constexpr u32 mask = (u32{1} << 27) - 1; // Three whole bits and 24 of fraction
    const u32 divisor = denominator << 1;
    u32 sum = ((numerator - denominator) << 1) & mask;
    u32 carry = 0;
    u64 quotient = 1;
    for (int step = 0; step < 24; ++step) {
        sum = (sum << 1) & mask;
        carry = (carry << 1) & mask;
        const s32 digit = divider_digits[((sum >> 21) << 6) | (carry >> 21)];
        const u32 added = digit == 1 ? (~divisor + 1) & mask : digit == -1 ? divisor : 0;
        const u32 next_sum = sum ^ carry ^ added;
        carry = (((sum & carry) | (sum & added) | (carry & added)) << 1) & mask;
        sum = next_sum;
        quotient = static_cast<u64>(static_cast<s64>(2 * quotient) + digit);
    }
    // Every quotient measured is the exact one cut or one more in its last kept bit; a fitted
    // entry that strays further isn't believed.
    const int drop = (exact >> 24) != 0 ? 1 : 0;
    const u64 cut = exact >> drop;
    const u64 stepped = quotient >> drop;
    return static_cast<u32>((stepped == cut + 1 ? stepped : cut) << drop);
}

} // namespace

u32 multiplier_loss(u32 mantissa_a, u32 mantissa_b) {
    // The second operand's Booth digits, -2 to 2, lowest first: digit i is bits 2i and 2i - 1
    // less twice bit 2i + 1. Its row is the first operand times the digit, at column 2i. A
    // positive row loses what it has below column 12. A negative one is kept as the complement
    // with a 1 to add at its lowest column; the 1 goes with the lost columns, so the row comes
    // out a whole 4096 lower, less what it had there. Rows 6 and up have nothing below column
    // 12, but row 7's 1 is missing all the same.
    u32 lost = 0;
    u32 below = 0;
    for (int i = 0; i < 6; ++i) {
        const u32 low = (mantissa_b >> (2 * i)) & 1;
        const u32 high = (mantissa_b >> (2 * i + 1)) & 1;
        const int digit = static_cast<int>(low + below) - 2 * static_cast<int>(high);
        below = high;
        if (digit == 0) {
            continue;
        }
        const u32 size = digit < 0 ? static_cast<u32>(-digit) : static_cast<u32>(digit);
        const u32 cut = ((mantissa_a * size) << (2 * i)) & 0xFFF;
        lost += digit > 0 ? cut : 0x1000 - cut;
    }
    const int seventh = static_cast<int>(((mantissa_b >> 14) & 1) + ((mantissa_b >> 13) & 1)) -
                        2 * static_cast<int>((mantissa_b >> 15) & 1);
    return lost + (seventh < 0 ? 1u << 14 : 0);
}

Result divide(u32 a, u32 b) {
    const u32 result_sign = sign(a) ^ sign(b);

    if (is_zero(b)) {
        return Result{
            .value = result_sign | maximum, .invalid = is_zero(a), .divide_by_zero = !is_zero(a)};
    }
    if (is_zero(a)) {
        return signed_zero(result_sign);
    }

    const u64 quotient = console_quotient(mantissa(a), mantissa(b));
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

    // A PS2's root comes from the divider, which never puts its last digit right: it's the
    // root cut to 24 bits, or one more when the root is close under the next one. Close is
    // measured, not derived: of 128,000 of a console's roots, 94 in 100 are one more exactly
    // when the next root's square is within 43/128 of 2^24 (experiments/2026-12-02/divider,
    // sqrt-rule.py). The rest wait on the divider's rule, as division's do.
    u64 root = integer_square_root(scaled);
    if ((root + 1) * (root + 1) - scaled <= (u64{43} << 17)) {
        ++root;
    }

    Result result = pack(0, halved + exponent_bias, static_cast<u32>(root));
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
