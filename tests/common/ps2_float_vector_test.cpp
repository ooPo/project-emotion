#include "common/ps2_float_vector.h"

#include <catch2/catch_test_macros.hpp>
#include <random>

// The vector operations must give exactly what the single ones do, lane by lane, flags and all.

namespace {

// Values that reach the edges: zeros with and without fractions, the largest exponent, tiny and
// huge ones that overflow or underflow together, and pairs close enough to cancel.
u32 interesting(std::mt19937& random, u32 near) {
    const u32 bits = static_cast<u32>(random());
    switch (random() % 8) {
    case 0: return bits & 0x807FFFFF;                         // Exponent 0
    case 1: return bits | 0x7F800000;                         // Exponent 255
    case 2: return (bits & 0x80FFFFFF) | 0x00800000;          // Exponent 1 or so
    case 3: return near ^ (bits & 0x8000000F);                // Cancels, or nearly, with `near`
    case 4: return (near & 0xFF800000) | (bits & 0x807FFFFF); // Same exponent as `near`
    case 5: return (bits & 0x80FFFFFF) | 0x7E000000;          // Large
    default: return bits;
    }
}

void check_same(const ps2_float::Results4& vector, const ps2_float::Results4& scalar,
                const ps2_float::Lanes& a, const ps2_float::Lanes& b) {
    for (u32 lane = 0; lane < 4; ++lane) {
        if (vector.value[lane] != scalar.value[lane]) {
            INFO("lane " << lane << ": " << std::hex << a[lane] << " and " << b[lane]);
            CHECK(vector.value[lane] == scalar.value[lane]);
        }
    }
    CHECK(vector.underflow == scalar.underflow);
    CHECK(vector.overflow == scalar.overflow);
}

} // namespace

TEST_CASE("vector float operations match the single ones exactly") {
    if (!ps2_float::vector_lanes_available()) {
        SKIP("this host has no AVX2");
    }

    std::mt19937 random{1234};
    for (int i = 0; i < 2'000'000; ++i) {
        ps2_float::Lanes a;
        ps2_float::Lanes b;
        for (u32 lane = 0; lane < 4; ++lane) {
            a[lane] = interesting(random, static_cast<u32>(random()));
            b[lane] = interesting(random, a[lane]);
        }

        const auto add = ps2_float::add4(a, b);
        const auto add_scalar = ps2_float::add4_scalar(a, b);
        if (add.value != add_scalar.value || add.underflow != add_scalar.underflow ||
            add.overflow != add_scalar.overflow) {
            check_same(add, add_scalar, a, b);
            return;
        }

        const auto product = ps2_float::multiply4(a, b);
        const auto product_scalar = ps2_float::multiply4_scalar(a, b);
        if (product.value != product_scalar.value ||
            product.underflow != product_scalar.underflow ||
            product.overflow != product_scalar.overflow) {
            check_same(product, product_scalar, a, b);
            return;
        }
    }
    SUCCEED();
}
