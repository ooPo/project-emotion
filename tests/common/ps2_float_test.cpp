#include "common/ps2_float.h"

#include <bit>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <limits>
#include <random>

namespace {

constexpr u32 one = 0x3F800000;
constexpr u32 two = 0x40000000;
constexpr u32 three = 0x40400000;
constexpr u32 minus_one = 0xBF800000;
constexpr u32 minus_zero = 0x80000000;
constexpr u32 largest = 0x7FFFFFFF;
constexpr u32 largest_negative = 0xFFFFFFFF;
constexpr u32 smallest = 0x00800000;

// Truncates an exact double to a float, as the PS2 rounds. A double holds every product of two
// floats exactly, so this is an independent check of the integer arithmetic.
u32 toward_zero(double exact) {
    auto value = static_cast<float>(exact);

    if (std::abs(static_cast<double>(value)) > std::abs(exact)) {
        value = std::nextafter(value, 0.0F);
    }
    return std::bit_cast<u32>(value);
}

double as_double(u32 value) {
    return static_cast<double>(std::bit_cast<float>(value));
}

// A value well inside the normal range, so that no result can overflow or underflow.
u32 random_value(std::mt19937& random) {
    const auto bits = static_cast<u32>(random());
    const auto more_bits = static_cast<u32>(random());
    const u32 sign = bits >> 31;
    const u32 exponent = 100 + more_bits % 56;
    const u32 fraction = bits & 0x7FFFFF;
    return (sign << 31) | (exponent << 23) | fraction;
}

} // namespace

TEST_CASE("simple sums are exact") {
    CHECK(ps2_float::add(one, one).value == two);
    CHECK(ps2_float::add(one, two).value == three);
    CHECK(ps2_float::subtract(three, two).value == one);
    CHECK(ps2_float::add(one, minus_one).value == 0);
}

TEST_CASE("an exact cancellation gives +0") {
    CHECK(ps2_float::add(minus_one, one).value == 0);
}

TEST_CASE("signed zeros add as the manual's table says") {
    CHECK(ps2_float::add(0, 0).value == 0);
    CHECK(ps2_float::add(0, minus_zero).value == 0);
    CHECK(ps2_float::add(minus_zero, 0).value == 0);
    CHECK(ps2_float::add(minus_zero, minus_zero).value == minus_zero);
    CHECK(ps2_float::subtract(0, 0).value == 0);
    CHECK(ps2_float::subtract(0, minus_zero).value == 0);
    CHECK(ps2_float::subtract(minus_zero, 0).value == minus_zero);
    CHECK(ps2_float::subtract(minus_zero, minus_zero).value == 0);
}

TEST_CASE("signed zeros multiply as the manual's table says") {
    CHECK(ps2_float::multiply(0, 0).value == 0);
    CHECK(ps2_float::multiply(0, minus_zero).value == minus_zero);
    CHECK(ps2_float::multiply(minus_zero, 0).value == minus_zero);
    CHECK(ps2_float::multiply(minus_zero, minus_zero).value == 0);
}

TEST_CASE("a small operand is lost beyond 24 bits of alignment") {
    CHECK(ps2_float::add(one, 0x20000000).value == one);
}

TEST_CASE("denormals are zero") {
    constexpr u32 denormal = 0x00000001;

    CHECK(ps2_float::is_zero(denormal));
    CHECK(ps2_float::add(denormal, one).value == one);
    CHECK(ps2_float::multiply(denormal, one).value == 0);
    CHECK(ps2_float::equal(denormal, 0));
}

TEST_CASE("exponent 255 is an ordinary number") {
    constexpr u32 infinity_bits = 0x7F800000;

    CHECK(ps2_float::multiply(infinity_bits, one).value == infinity_bits);
    CHECK_FALSE(ps2_float::multiply(infinity_bits, one).overflow);
}

TEST_CASE("exponent overflow clamps to Fmax") {
    const auto result = ps2_float::multiply(0x7F000000, 0x7F000000);

    CHECK(result.value == largest);
    CHECK(result.overflow);
    CHECK(result.exponent >= 255);

    CHECK(ps2_float::multiply(0x7F000000, 0xFF000000).value == largest_negative);
    CHECK(ps2_float::add(largest, largest).value == largest);
    CHECK(ps2_float::add(largest, largest).overflow);
}

TEST_CASE("exponent underflow clamps to zero with its sign") {
    const auto result = ps2_float::multiply(smallest, 0x80800000);

    CHECK(result.value == minus_zero);
    CHECK(result.underflow);
}

TEST_CASE("a difference that falls below the range underflows") {
    const auto result = ps2_float::subtract(0x00800001, smallest);

    CHECK(result.value == 0);
    CHECK(result.underflow);
}

// As our console's ADD.S and VU1's ADD both do: the exponent is 0, so it reads as zero, and the
// fraction of the normalised difference is still there.
TEST_CASE("a sum that underflows keeps its fraction") {
    const auto result = ps2_float::subtract(smallest, 0x00FFFFFE);

    CHECK(result.value == 0x807FFFFC);
    CHECK(result.underflow);
    CHECK(ps2_float::is_zero(result.value));

    CHECK(ps2_float::subtract(0x01644DA8, 0x01290EBB).value == 0x006CFBB4);
    CHECK(ps2_float::add(0x81AB6607, 0x01BB580B).value == 0x007F2040);
}

TEST_CASE("multiplication gives the product cut, or a step less where its rows lose it") {
    std::mt19937 random{1};
    int lower = 0;

    for (int i = 0; i < 1'000'000; ++i) {
        const u32 a = random_value(random);
        const u32 b = random_value(random);

        const u32 exact = toward_zero(as_double(a) * as_double(b));
        const u32 result = ps2_float::multiply(a, b).value;

        if (result != exact && (result + 1 != exact || exact == 0)) {
            FAIL("multiply " << a << " by " << b);
        }
        lower += result != exact;
    }

    // About one random product in a thousand, as on a PS2.
    CHECK(lower > 500);
    CHECK(lower < 5000);
}

TEST_CASE("1.0 times x is mostly a step under x, and x times 1.0 is x, as on a PS2") {
    constexpr u32 one = 0x3F800000;

    // A console's answers (fpu-arithmetic). The second operand's Booth digits make the rows,
    // and a negative digit's row comes out low; the first operand only fills them.
    CHECK(ps2_float::multiply(one, 0x3F800003).value == 0x3F800002); // Digit 0 is -1
    CHECK(ps2_float::multiply(one, 0x3F808000).value == 0x3F807FFF); // Digit 7 is -2
    CHECK(ps2_float::multiply(one, 0x3F802000).value == 0x3F802000); // Digit 6 is -2: exact
    CHECK(ps2_float::multiply(one, 0x3F803000).value == 0x3F803000); // Digit 6 is -1: exact
    CHECK(ps2_float::multiply(0x3F800003, one).value == 0x3F800003);
    CHECK(ps2_float::multiply(0x3F803000, one).value == 0x3F803000);
}

TEST_CASE("division gives the quotient cut, or one more in its last place") {
    std::mt19937 random{2};

    for (int i = 0; i < 1'000'000; ++i) {
        const u32 a = random_value(random);
        const u32 b = random_value(random);

        // A PS2's divider never puts its last digit right, so the result is the quotient cut
        // or the next number up. Checked by multiplying back.
        const u32 result = ps2_float::divide(a, b).value;
        const double got = std::abs(as_double(result));
        const float after =
            std::nextafter(static_cast<float>(got), std::numeric_limits<float>::max());
        const double next =
            static_cast<double>(std::nextafter(after, std::numeric_limits<float>::max()));
        const double before = static_cast<double>(std::nextafter(static_cast<float>(got), 0.0F));
        const long double dividend = std::abs(static_cast<long double>(as_double(a)));
        const long double divisor = std::abs(static_cast<long double>(as_double(b)));

        if (before * divisor >= dividend || next * divisor <= dividend) {
            FAIL("divide " << a << " by " << b);
        }
    }
}

TEST_CASE("division is a console's where that's measured") {
    // Exact quotients are given exactly.
    CHECK(ps2_float::divide(0x40C00000, 0x40000000).value == 0x40400000); // 6 / 2
    CHECK(ps2_float::divide(0x3F800000, 0x40800000).value == 0x3E800000); // 1 / 4
    // A numerator one unit under its divisor gives the quotient's next number up.
    CHECK(ps2_float::divide(0x3FBFFFFF, 0x3FC00000).value == 0x3F7FFFFF);
    // One unit over it gives one more for a divisor under 1.375 and the cut quotient past it.
    CHECK(ps2_float::divide(0x3FA00001, 0x3FA00000).value == 0x3F800001);
    CHECK(ps2_float::divide(0x3FC00001, 0x3FC00000).value == 0x3F800000);
}

TEST_CASE("square roots are the root cut, or one more in its last place") {
    std::mt19937 random{3};

    for (int i = 0; i < 1'000'000; ++i) {
        const u32 a = random_value(random) & 0x7FFFFFFF;

        const u32 result = ps2_float::square_root(a).value;
        const double got = as_double(result);
        const double next = static_cast<double>(
            std::nextafter(static_cast<float>(got), std::numeric_limits<float>::max()));
        const double before = static_cast<double>(std::nextafter(static_cast<float>(got), 0.0F));
        const double value = as_double(a);

        if ((got * got > value && before * before > value) || next * next <= value) {
            FAIL("square root of " << a);
        }
    }
    // An exact root is given exactly.
    CHECK(ps2_float::square_root(0x40800000).value == 0x40000000); // 4
    CHECK(ps2_float::square_root(0x40100000).value == 0x3FC00000); // 2.25

    // A console's roots that one threshold on the remainder got wrong and the divider's digit
    // table, fitted to quotients, gets right (experiments/2026-12-02/divider/sqrt-table.cpp).
    CHECK(ps2_float::square_root(0x3F9697AC).value == 0x3F8AD662);
    CHECK(ps2_float::square_root(0x3FC15B57).value == 0x3F9D51FD);
    CHECK(ps2_float::square_root(0x3FD2C5C7).value == 0x3FA440A4);
    CHECK(ps2_float::square_root(0x3F9919BE).value == 0x3F8BFD24);
}

TEST_CASE("addition stays within a unit of the exact answer") {
    std::mt19937 random{4};

    for (int i = 0; i < 1'000'000; ++i) {
        const u32 a = random_value(random);
        const u32 b = random_value(random);

        const auto got = static_cast<std::int64_t>(ps2_float::add(a, b).value & 0x7FFFFFFF);
        const auto expected =
            static_cast<std::int64_t>(toward_zero(as_double(a) + as_double(b)) & 0x7FFFFFFF);

        if (got == 0 || expected == 0) {
            continue;
        }
        if (std::abs(got - expected) > 1) {
            FAIL("add " << a << " and " << b);
        }
    }
}

TEST_CASE("addition agrees with the host when no bits are lost") {
    std::mt19937 random{5};

    for (int i = 0; i < 1'000'000; ++i) {
        const u32 a = random_value(random);
        const u32 b = (random_value(random) & 0x807FFFFF) | (a & 0x7F800000);

        const u32 expected = toward_zero(as_double(a) + as_double(b));

        if (ps2_float::add(a, b).value != expected && expected != 0x80000000) {
            FAIL("add " << a << " and " << b);
        }
    }
}

TEST_CASE("a cut quotient or root is the console's, or one less in its last place") {
    // What the playable emulator's vector units take instead of stepping the divider
    // (docs/layers.md, "Fast floats"): the same flags, and a value the same or one below.
    using ps2_float::Divider;
    std::mt19937 random{4};
    int quotients_below = 0;
    int roots_below = 0;

    for (int i = 0; i < 200'000; ++i) {
        const u32 a = random_value(random);
        const u32 b = random_value(random);

        const ps2_float::Result stepped = ps2_float::divide(a, b);
        const ps2_float::Result cut = ps2_float::divide(a, b, Divider::Cut);
        const u32 below = stepped.value - cut.value;
        if (below > 1 || cut.invalid != stepped.invalid ||
            cut.divide_by_zero != stepped.divide_by_zero) {
            FAIL("divide " << a << " by " << b);
        }
        quotients_below += static_cast<int>(below);

        const u32 root = ps2_float::square_root(a).value;
        const u32 cut_root = ps2_float::square_root(a, Divider::Cut).value;
        if (root - cut_root > 1) {
            FAIL("square root of " << a);
        }
        roots_below += static_cast<int>(root - cut_root);

        // A reciprocal root divides by a root, so two last places can go: the root's, which
        // makes the quotient larger by up to two, and the quotient's own.
        const u32 reciprocal = ps2_float::reciprocal_square_root(a, b).value;
        const u32 cut_reciprocal = ps2_float::reciprocal_square_root(a, b, Divider::Cut).value;
        const u32 apart =
            reciprocal > cut_reciprocal ? reciprocal - cut_reciprocal : cut_reciprocal - reciprocal;
        if (apart > 2) {
            FAIL("reciprocal root of " << b << " under " << a);
        }
    }
    // And the stepping does something: a good share of each come out one more.
    CHECK(quotients_below > 30'000);
    CHECK(roots_below > 30'000);
}

TEST_CASE("division follows the manual's table") {
    constexpr u32 value = 0x40000000;

    const auto zero_by_zero = ps2_float::divide(0, 0);
    CHECK(zero_by_zero.value == largest);
    CHECK(zero_by_zero.invalid);
    CHECK_FALSE(zero_by_zero.divide_by_zero);

    CHECK(ps2_float::divide(0, minus_zero).value == largest_negative);
    CHECK(ps2_float::divide(minus_zero, 0).value == largest_negative);
    CHECK(ps2_float::divide(minus_zero, minus_zero).value == largest);

    const auto by_zero = ps2_float::divide(value, 0);
    CHECK(by_zero.value == largest);
    CHECK(by_zero.divide_by_zero);
    CHECK_FALSE(by_zero.invalid);

    CHECK(ps2_float::divide(value, minus_zero).value == largest_negative);
    CHECK(ps2_float::divide(value | 0x80000000, 0).value == largest_negative);
    CHECK(ps2_float::divide(value | 0x80000000, minus_zero).value == largest);
}

TEST_CASE("a zero dividend keeps the combined sign") {
    CHECK(ps2_float::divide(0, one).value == 0);
    CHECK(ps2_float::divide(0, minus_one).value == minus_zero);
}

TEST_CASE("square root handles zero and negatives") {
    CHECK(ps2_float::square_root(0).value == 0);
    CHECK(ps2_float::square_root(minus_zero).value == 0); // +0, as a PS2 gives
    CHECK_FALSE(ps2_float::square_root(minus_zero).invalid);

    const auto negative = ps2_float::square_root(0xC0800000); // -4
    CHECK(negative.value == two);
    CHECK(negative.invalid);
}

TEST_CASE("reciprocal square root by zero takes the numerator's sign") {
    CHECK(ps2_float::reciprocal_square_root(one, 0x40800000).value == 0x3F000000);

    const auto zero_by_zero = ps2_float::reciprocal_square_root(0, 0);
    CHECK(zero_by_zero.value == largest);
    CHECK(zero_by_zero.invalid);

    // Measured on the console: the zero under the root gives its sign to nothing.
    CHECK(ps2_float::reciprocal_square_root(0, minus_zero).value == largest);
    CHECK(ps2_float::reciprocal_square_root(minus_zero, 0).value == largest_negative);
    CHECK(ps2_float::reciprocal_square_root(minus_zero, minus_zero).value == largest_negative);

    const auto by_zero = ps2_float::reciprocal_square_root(one, 0);
    CHECK(by_zero.value == largest);
    CHECK(by_zero.divide_by_zero);

    const auto negative = ps2_float::reciprocal_square_root(one, 0xC0800000);
    CHECK(negative.value == 0x3F000000);
    CHECK(negative.invalid);
}

TEST_CASE("integers convert with truncation") {
    CHECK(ps2_float::from_int(0) == 0);
    CHECK(ps2_float::from_int(1) == one);
    CHECK(ps2_float::from_int(-1) == minus_one);
    CHECK(ps2_float::from_int(0x01000001) == 0x4B800000);
    CHECK(ps2_float::from_int(std::numeric_limits<s32>::min()) == 0xCF000000);
    CHECK(ps2_float::from_int(std::numeric_limits<s32>::max()) == 0x4EFFFFFF);
}

TEST_CASE("floats convert to integers toward zero") {
    CHECK(ps2_float::to_int(one) == 1);
    CHECK(ps2_float::to_int(minus_one) == -1);
    CHECK(ps2_float::to_int(0x3FC00000) == 1);  // 1.5
    CHECK(ps2_float::to_int(0xBFC00000) == -1); // -1.5
    CHECK(ps2_float::to_int(0x3F000000) == 0);  // 0.5
    CHECK(ps2_float::to_int(0) == 0);
}

TEST_CASE("float conversion clamps above exponent 0x9D") {
    CHECK(ps2_float::to_int(0x4E800000) == 0x40000000);
    CHECK(ps2_float::to_int(0x4F000000) == std::numeric_limits<s32>::max());
    CHECK(ps2_float::to_int(0xCF000000) == std::numeric_limits<s32>::min());
    CHECK(ps2_float::to_int(largest) == std::numeric_limits<s32>::max());
}

TEST_CASE("comparisons ignore the sign of zero") {
    CHECK(ps2_float::equal(0, minus_zero));
    CHECK_FALSE(ps2_float::less(minus_zero, 0));
    CHECK(ps2_float::less(minus_one, one));
    CHECK(ps2_float::less(one, two));
    CHECK(ps2_float::less(0xC0000000, minus_one));
}

TEST_CASE("ordering separates the zeros") {
    CHECK(ps2_float::ordered_less(minus_zero, 0));
    CHECK_FALSE(ps2_float::ordered_less(0, minus_zero));
    CHECK(ps2_float::ordered_less(minus_one, minus_zero));
    CHECK(ps2_float::ordered_less(0, one));
}
