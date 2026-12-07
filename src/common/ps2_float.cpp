#include "common/ps2_float.h"

#include <array>
#include <bit>
#include <cmath>
#include <limits>

namespace ps2_float {

using namespace detail;
namespace {

// The largest integer whose square doesn't exceed `value`, which is under 2^53: the host's root
// of it as a double is that or one off.
u64 integer_square_root(u64 value) {
    u64 root = static_cast<u64>(std::sqrt(static_cast<double>(value)));
    while (root * root > value) {
        --root;
    }
    while ((root + 1) * (root + 1) <= value) {
        ++root;
    }
    return root;
}

// A PS2's divider doesn't cut its quotient: it gives the quotient cut to 24 bits or one more,
// and which is settled by how it steps (docs/hardware/vu-hardware.md, "The divider"). What's
// measured of it: the first subtraction is exact, then it takes a digit of -1, 0 or 1 a step,
// keeping the remainder as two words, a sum and a carry, and never puts the last digit right.
// The digit goes by the top six bits of each word and by the digit before. The rule here, +1
// from 3/4 and -1 below -3/4 on the two cuts' sum, is the measured one; the entries below are
// where a table fitted to 200,000 of a console's quotients differs from it, for each digit
// before. That table gives 998 of 1,000 of a console's quotients it wasn't fitted to, where
// one without the digit before gives 974: it's a fit, to be replaced by the rule when that's
// found (experiments/2026-12-02/divider: table-prev.cpp learns it, emit-prev.py writes this).
constexpr u16 divider_fitted[] = {
    225,   229,   481,   1240,  1244,  1492,  1496,  1500,  1744,  1748,  1752,  1756,  1996,
    2000,  2004,  2008,  2290,  2294,  2497,  2546,  3053,  3256,  3302,  3508,  3554,  3760,
    3764,  4012,  4016,  4306,  4310,  4516,  4562,  4768,  5069,  5314,  5318,  5570,  6322,
    6326,  6529,  6578,  6597,  7085,  7330,  7334,  7586,  8322,  8326,  8338,  8342,  8578,
    8582,  8594,  9346,  9350,  9602,  9613,  12321, 12325, 12370, 12374, 12577, 12626, 13133,
    13336, 13340, 13378, 13382, 13588, 13592, 13596, 13634, 13840, 13844, 13848, 14092, 14096,
    14100, 14341, 14386, 14390, 14593, 14642, 15149, 15394, 15398, 15650, 16409, 16661, 17120,
    17410, 17414, 17666, 18957, 24680, 24688, 24729, 24932, 24981, 25184, 25188, 25440, 25688,
    25730, 25734, 25940, 25986, 28712, 28716, 28720, 28724, 28728, 28761, 28964, 28976, 28980,
    29013, 29216, 29220, 29224, 29228, 29472, 29476, 29720, 29762, 29766, 29972, 30018, 30721,
    30725, 30977, 31029, 32993, 32997, 33249, 34008, 34012, 34050, 34260, 34264, 34268, 34512,
    34516, 34520, 34524, 34528, 34764, 34768, 34772, 35772, 36024, 36028, 36276, 36280, 36780,
    41057, 41061, 41110, 41313, 41362, 41598, 41869, 42072, 42076, 42324, 42328, 42332, 42370,
    42576, 42580, 42584, 42588, 42828, 42832, 42836, 42840, 43073, 43077, 43122, 43329, 43378,
    44088, 44092, 44340, 44592, 44596, 44600, 44844, 44848, 44852, 45089, 45093, 45138, 45142,
    45345, 45394, 45901, 46104, 46108, 46146, 46150, 46356, 46360, 46364, 46402, 46608, 46612,
    46616, 46620, 46860, 46864, 46868, 46872, 47109, 47154, 47158, 47361, 47410, 47917, 48162,
    48166, 48418,
};

constexpr auto divider_digits = [] {
    std::array<s8, 3 * 4096> digits{};
    for (u32 i = 0; i < digits.size(); ++i) {
        s32 sum = static_cast<s32>((((i >> 6) & 63) + (i & 63)) & 63);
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
u32 console_quotient(u32 numerator, u32 denominator, Divider divider) {
    const u64 exact = (u64{numerator} << 24) / denominator;
    if (divider == Divider::Cut) {
        return static_cast<u32>(exact);
    }
    if (exact * denominator == u64{numerator} << 24) {
        return static_cast<u32>(exact); // An exact quotient is given exactly
    }
    constexpr u32 mask = (u32{1} << 27) - 1; // Three whole bits and 24 of fraction
    const u32 divisor = denominator << 1;
    u32 sum = ((numerator - denominator) << 1) & mask;
    u32 carry = 0;
    u64 quotient = 1;
    s32 digit = 1; // The first subtraction
    for (int step = 0; step < 24; ++step) {
        sum = (sum << 1) & mask;
        carry = (carry << 1) & mask;
        digit = divider_digits[(static_cast<u32>(digit + 1) << 12) | ((sum >> 21) << 6) |
                               (carry >> 21)];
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

// The root of a mantissa (with its top bit, and doubled when the exponent is odd) as a PS2's
// divider leaves it, 24 bits. The divider steps a root as it steps a quotient, with the root
// so far where the divisor stands: for w = 2^j (X - S^2) / 2, a step is
// w' = 2w - q (S + q 2^-(j+2)) and S' = S + q 2^-(j+1). The digit comes from the division's own
// table, fitted to quotients alone, and that gives 995 of 1,000 of a console's roots
// (experiments/2026-12-02/divider/sqrt-table.cpp), where one threshold on the remainder gave
// 944: one unit, picking its digits one way for both.
u32 console_root(u32 radicand, bool odd, Divider divider) {
    constexpr int fraction = 54; // Far enough down for the last step's 2^-25
    constexpr u64 mask = (u64{1} << (3 + fraction)) - 1;
    constexpr u64 one = u64{1} << fraction;
    const u64 scaled = u64{radicand} << (fraction_bits + (odd ? 1 : 0));
    const u64 cut = integer_square_root(scaled);
    if (divider == Divider::Cut || cut * cut == scaled) {
        return static_cast<u32>(cut); // An exact root is taken as given exactly, as a quotient is
    }
    u64 sum =
        ((((u64{radicand} << (odd ? 1 : 0)) << (fraction - fraction_bits)) - one) >> 1) & mask;
    u64 carry = 0;
    u64 root = one;
    s32 digit = 1; // The first subtraction, of 1
    for (int step = 0; step < 24; ++step) {
        sum = (sum << 1) & mask;
        carry = (carry << 1) & mask;
        digit = divider_digits[(static_cast<u32>(digit + 1) << 12) |
                               (static_cast<u32>(sum >> (fraction - 3)) << 6) |
                               static_cast<u32>(carry >> (fraction - 3))];
        const u64 place = u64{1} << (fraction - step - 2);
        const u64 added = digit == 1    ? (~(root + place) + 1) & mask
                          : digit == -1 ? (root - place) & mask
                                        : 0;
        const u64 next_sum = sum ^ carry ^ added;
        carry = (((sum & carry) | (sum & added) | (carry & added)) << 1) & mask;
        sum = next_sum;
        root = digit == 1 ? root + 2 * place : digit == -1 ? root - 2 * place : root;
    }
    // Every root measured is the exact one cut or one more; a fitted entry that strays further
    // isn't believed.
    const u64 stepped = root >> (fraction - fraction_bits);
    return static_cast<u32>(stepped == cut + 1 ? stepped : cut);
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

Result divide(u32 a, u32 b, Divider divider) {
    const u32 result_sign = sign(a) ^ sign(b);

    if (is_zero(b)) {
        return Result{
            .value = result_sign | maximum, .invalid = is_zero(a), .divide_by_zero = !is_zero(a)};
    }
    if (is_zero(a)) {
        return signed_zero(result_sign);
    }

    const u64 quotient = console_quotient(mantissa(a), mantissa(b), divider);
    const bool whole = (quotient >> 24) != 0;
    const int result_exponent = static_cast<int>(exponent(a)) - static_cast<int>(exponent(b)) +
                                exponent_bias - (whole ? 0 : 1);

    return pack(result_sign, result_exponent, static_cast<u32>(quotient >> (whole ? 1 : 0)));
}

Result square_root(u32 value, Divider divider) {
    // The root of either zero is +0 on a PS2 (ps2autotests' cpu/ee_fpu/sqrt).
    if (is_zero(value)) {
        return signed_zero(0);
    }

    const int unbiased = static_cast<int>(exponent(value)) - exponent_bias;
    const bool odd = (unbiased & 1) != 0;
    const int halved = (unbiased - (odd ? 1 : 0)) / 2;

    const u64 root = console_root(mantissa(value), odd, divider);

    Result result = pack(0, halved + exponent_bias, static_cast<u32>(root));
    result.invalid = sign(value) != 0;
    return result;
}

Result reciprocal_square_root(u32 a, u32 b, Divider divider) {
    // By zero the result is the largest number with the numerator's sign: the zero's own sign
    // doesn't count, as a PS2's RSQRT.S shows (ps2autotests' cpu/ee_fpu/sqrt).
    if (is_zero(b)) {
        return Result{
            .value = sign(a) | maximum, .invalid = is_zero(a), .divide_by_zero = !is_zero(a)};
    }

    Result result = divide(a, square_root(magnitude(b), divider).value, divider);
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
