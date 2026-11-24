#include "common/host_float.h"
#include "vu/vector_unit.h"
#include "vu/vu_arithmetic.h"
#include "common/ps2_float.h"

#include <array>
#include <catch2/catch_test_macros.hpp>
#include <iterator>
#include <random>
#include <utility>

// Encodings come from the real assembler, and use $vf1 = $vf2 op $vf3 unless noted.

namespace {

constexpr u32 zero = 0;
constexpr u32 one = 0x3F800000;
constexpr u32 two = 0x40000000;
constexpr u32 three = 0x40400000;
constexpr u32 four = 0x40800000;
constexpr u32 five = 0x40A00000;
constexpr u32 six = 0x40C00000;
constexpr u32 minus_one = 0xBF800000;
constexpr u32 minus_two = 0xC0000000;
constexpr u32 huge = 0x7F000000;
constexpr u32 tiny = 0x00800000;
constexpr u32 largest = 0x7FFFFFFF;

constexpr u32 vadd = 0x4BE31068;
constexpr u32 vsub = 0x4BE3106C;
constexpr u32 vmul = 0x4BE3106A;
constexpr u32 vmadd = 0x4BE31069;
constexpr u32 vmsub = 0x4BE3106D;
constexpr u32 vmax = 0x4BE3106B;
constexpr u32 vmini = 0x4BE3106F;
constexpr u32 vaddi = 0x4BE01062;
constexpr u32 vaddq = 0x4BE01060;
constexpr u32 vaddx = 0x4BE31040;
constexpr u32 vaddw = 0x4BE31043;
constexpr u32 vmulx = 0x4BE31058;
constexpr u32 vmuli = 0x4BE0105E;
constexpr u32 vmulq = 0x4BE0105C;
constexpr u32 vmaxx = 0x4BE31050;
constexpr u32 vmaxi = 0x4BE0105D;
constexpr u32 vminii = 0x4BE0105F;
constexpr u32 vopmsub_swapped = 0x4BC2186E; // $vf1 = ACC - $vf3 op $vf2
constexpr u32 vadda = 0x4BE21ABC;           // Sources are $vf3 and $vf2
constexpr u32 vmula = 0x4BE312BE;
constexpr u32 vmsuba = 0x4BE21AFD;
constexpr u32 vmaddax = 0x4BE310BC;
constexpr u32 vopmula = 0x4BC312FE;
constexpr u32 vabs = 0x4BE111FD; // $vf1 = abs($vf2)
constexpr u32 vitof0 = 0x4BE1113C;
constexpr u32 vitof4 = 0x4BE1113D;
constexpr u32 vitof15 = 0x4BE1113F;
constexpr u32 vftoi0 = 0x4BE1117C;
constexpr u32 vftoi4 = 0x4BE1117D;
constexpr u32 vclipw = 0x4BC311FF; // Clips $vf2 against $vf3w
constexpr u32 vdiv = 0x4A8313BC;   // Q = $vf2x / $vf3y
constexpr u32 vsqrt = 0x4AA303BD;  // Q = sqrt($vf3y)
constexpr u32 vrsqrt = 0x4A8313BE; // Q = $vf2x / sqrt($vf3y)
constexpr u32 vwaitq = 0x4A0003BF;
constexpr u32 vrget = 0x4BE1043D;
constexpr u32 vrnext = 0x4BE1043C;
constexpr u32 vrinit = 0x4A00143E; // R = $vf2x
constexpr u32 vrxor = 0x4A00143F;

constexpr u32 dest_of(u32 raw, u32 dest) {
    return (raw & ~(15u << 21)) | (dest << 21);
}

constexpr u32 mac_z_x = 1u << 3;
constexpr u32 mac_z_w = 1u << 0;
constexpr u32 mac_s_x = 1u << 7;
constexpr u32 mac_u_x = 1u << 11;
constexpr u32 mac_o_x = 1u << 15;
constexpr u32 mac_o_y = 1u << 14;

constexpr u32 status_z = 1u << 0;
constexpr u32 status_s = 1u << 1;
constexpr u32 status_u = 1u << 2;
constexpr u32 status_o = 1u << 3;
constexpr u32 status_i = 1u << 4;
constexpr u32 status_d = 1u << 5;
constexpr u32 sticky_z = 1u << 6;
constexpr u32 sticky_o = 1u << 9;
constexpr u32 sticky_u = 1u << 8;
constexpr u32 sticky_i = 1u << 10;
constexpr u32 sticky_d = 1u << 11;

struct Rig {
    VectorUnit unit{VuConfig::vu0()};
    VuRegisters& r = unit.registers();

    void set(const VuVector& a, const VuVector& b) {
        r.vf[2] = a;
        r.vf[3] = b;
    }

    void run(u32 raw) { REQUIRE(execute_vu_arithmetic(unit, raw)); }
};

} // namespace

TEST_CASE("basic operations work per lane") {
    Rig rig;
    rig.set({one, two, three, four}, {one, one, two, one});

    rig.run(vadd);
    CHECK(rig.r.vf[1] == VuVector{two, three, five, five});

    rig.run(vsub);
    CHECK(rig.r.vf[1] == VuVector{zero, one, one, three});

    rig.run(vmul);
    CHECK(rig.r.vf[1] == VuVector{one, two, six, four});
}

TEST_CASE("the kernel's VSUB clears a register") {
    Rig rig;
    rig.r.vf[1] = {one, one, one, one};

    rig.run(0x4BE0006C); // VSUB.xyzw $vf1, $vf0, $vf0

    CHECK(rig.r.vf[1] == VuVector{zero, zero, zero, zero});
}

TEST_CASE("dest protects unselected lanes") {
    Rig rig;
    rig.set({one, one, one, one}, {one, one, one, one});
    rig.r.vf[1] = {six, six, six, six};

    rig.run(dest_of(vadd, 0b1010)); // x and z

    CHECK(rig.r.vf[1] == VuVector{two, six, two, six});
}

TEST_CASE("VF00 can't be changed") {
    Rig rig;
    rig.set({one, one, one, one}, {one, one, one, one});

    rig.run(0x4BE30028); // VADD.xyzw $vf0, $vf2, $vf3

    CHECK(rig.r.vf[0] == VuVector{0, 0, 0, one});
}

TEST_CASE("broadcast forms use one lane of ft") {
    Rig rig;
    rig.set({one, one, one, one}, {two, three, zero, four});

    rig.run(vaddx);
    CHECK(rig.r.vf[1] == VuVector{three, three, three, three});

    rig.run(vaddw);
    CHECK(rig.r.vf[1] == VuVector{five, five, five, five});

    rig.run(vmulx);
    CHECK(rig.r.vf[1] == VuVector{two, two, two, two});
}

TEST_CASE("I and Q forms use those registers") {
    Rig rig;
    rig.set({two, two, two, two}, {});
    rig.r.i = three;
    rig.r.q = four;

    rig.run(vaddi);
    CHECK(rig.r.vf[1][0] == five);

    rig.run(vmuli);
    CHECK(rig.r.vf[1][0] == six);

    rig.run(vaddq);
    CHECK(rig.r.vf[1][0] == six);

    rig.run(vmulq);
    CHECK(rig.r.vf[1][0] == 0x41000000);
}

TEST_CASE("accumulator forms leave VF registers alone") {
    Rig rig;
    rig.set({two, two, two, two}, {three, three, three, three});
    rig.r.vf[1] = {one, one, one, one};

    rig.run(vmula);

    CHECK(rig.r.acc == VuVector{six, six, six, six});
    CHECK(rig.r.vf[1][0] == one);
}

TEST_CASE("multiply-add combines with ACC") {
    Rig rig;
    rig.set({two, two, two, two}, {one, one, one, one});
    rig.r.acc = {three, three, three, three};

    rig.run(vmadd);
    CHECK(rig.r.vf[1] == VuVector{five, five, five, five});

    rig.run(vmsub);
    CHECK(rig.r.vf[1] == VuVector{one, one, one, one});
}

TEST_CASE("multiply-add accumulates in the A form") {
    Rig rig;
    rig.set({two, two, two, two}, {one, zero, zero, zero});
    rig.r.acc = {three, three, three, three};

    rig.run(vmaddax);

    CHECK(rig.r.acc == VuVector{five, five, five, five});
}

TEST_CASE("the A forms subtract too") {
    Rig rig;
    rig.set({two, two, two, two}, {one, one, one, one});
    rig.r.acc = {three, three, three, three};

    rig.run(vmsuba);

    CHECK(rig.r.acc[0] == one);
}

TEST_CASE("adda adds into ACC") {
    Rig rig;
    rig.set({two, two, two, two}, {one, one, one, one});

    rig.run(vadda);

    CHECK(rig.r.acc[0] == three);
}

TEST_CASE("the outer product pair makes a cross product") {
    Rig rig;
    rig.set({one, zero, zero, zero}, {zero, one, zero, zero}); // X cross Y

    rig.run(vopmula);
    rig.run(vopmsub_swapped); // The operands swap, as in the manual's example

    CHECK(rig.r.vf[1][2] == one);
}

TEST_CASE("the outer product pair gives each lane's exact result and flags") {
    // Lanes, flags and stickies as each lane's scalar multiply and subtract give them.
    struct Expected {
        VuVector value;
        u32 mac = 0;
        u32 status = 0;
    };
    const auto flags_of = [](u32 lane, const ps2_float::Result& result) {
        const u32 bit = 1u << (3 - lane);
        return (ps2_float::is_zero(result.value) ? bit : 0) |
               (ps2_float::sign(result.value) != 0 ? bit << 4 : 0) |
               (result.underflow ? bit << 8 : 0) | (result.overflow ? bit << 12 : 0);
    };
    const auto status_of = [](u32 mac, u32 sticky) {
        const u32 current = ((mac & 0x000F) != 0 ? status_z : 0) |
                            ((mac & 0x00F0) != 0 ? status_s : 0) |
                            ((mac & 0x0F00) != 0 ? status_u : 0) |
                            ((mac & 0xF000) != 0 ? status_o : 0);
        return current | ((current | sticky) << 6);
    };
    const auto outer = [&](const VuVector& start, const VuVector& a, const VuVector& b,
                           const VuVector* acc) {
        constexpr std::array<u32, 3> first = {1, 2, 0};
        constexpr std::array<u32, 3> second = {2, 0, 1};
        Expected expected{start};
        u32 sticky = 0;
        for (u32 lane = 0; lane < 3; ++lane) {
            const ps2_float::Result product = ps2_float::multiply(a[first[lane]], b[second[lane]]);
            ps2_float::Result result = product;
            if (acc != nullptr) {
                sticky |= (ps2_float::is_zero(product.value) ? status_z : 0) |
                          (ps2_float::sign(product.value) != 0 ? status_s : 0) |
                          (product.underflow ? status_u : 0) | (product.overflow ? status_o : 0);
                result = ps2_float::subtract((*acc)[lane], product.value);
            }
            expected.value[lane] = result.value;
            expected.mac |= flags_of(lane, result);
        }
        expected.status = status_of(expected.mac, sticky);
        return expected;
    };

    std::mt19937 random{7};
    constexpr std::array<u32, 8> specials = {zero, 0x80000000, one, minus_one, huge,
                                              tiny, largest, 0xFF7FFFFF};
    const auto any = [&]() -> u32 {
        const u32 roll = random() % 4;
        if (roll == 0) {
            return specials[random() % specials.size()];
        }
        // Exponents near each other, so that subtraction cancels often.
        return roll == 1 ? (static_cast<u32>(random()) & 0x80FFFFFF) | 0x3F000000
                         : static_cast<u32>(random());
    };
    const auto vector = [&] { return VuVector{any(), any(), any(), any()}; };

    for (int trial = 0; trial < 20000; ++trial) {
        Rig rig;
        rig.set(vector(), vector());
        rig.r.acc = vector();
        rig.r.vf[1] = vector();
        const VuVector a = rig.r.vf[2];
        const VuVector b = rig.r.vf[3];

        const Expected product = outer(rig.r.acc, a, b, nullptr);
        rig.run(vopmula);
        REQUIRE(rig.r.acc == product.value);
        REQUIRE(rig.r.mac == product.mac);
        REQUIRE(rig.r.status == product.status);

        rig.r.status = 0;
        const VuVector acc = rig.r.acc;
        const Expected difference = outer(rig.r.vf[1], b, a, &acc); // The swapped form
        rig.run(vopmsub_swapped);
        REQUIRE(rig.r.vf[1] == difference.value);
        REQUIRE(rig.r.mac == difference.mac);
        REQUIRE(rig.r.status == difference.status);
    }
}

TEST_CASE("max and min choose by value") {
    Rig rig;
    rig.set({one, minus_two, three, zero}, {two, minus_one, one, 0x80000000});

    rig.run(vmax);
    CHECK(rig.r.vf[1] == VuVector{two, minus_one, three, zero});

    rig.run(vmini);
    CHECK(rig.r.vf[1] == VuVector{one, minus_two, one, 0x80000000});
}

TEST_CASE("max and min have broadcast and I forms") {
    Rig rig;
    rig.set({one, one, one, one}, {three, zero, zero, zero});
    rig.r.i = two;

    rig.run(vmaxx);
    CHECK(rig.r.vf[1][0] == three);

    rig.run(vmaxi);
    CHECK(rig.r.vf[1][0] == two);

    rig.run(vminii);
    CHECK(rig.r.vf[1][0] == one);
}

TEST_CASE("max, min and abs leave the flags alone") {
    Rig rig;
    rig.r.mac = 0x1234;
    rig.r.status = 0x55;
    rig.set({one, one, one, one}, {two, two, two, two});

    rig.run(vmax);
    rig.run(vabs);

    CHECK(rig.r.mac == 0x1234);
    CHECK(rig.r.status == 0x55);
}

TEST_CASE("abs clears signs") {
    Rig rig;
    rig.r.vf[2] = {minus_one, one, minus_two, zero};

    rig.run(vabs);

    CHECK(rig.r.vf[1] == VuVector{one, one, two, zero});
}

TEST_CASE("MAC flags report each lane, with x in the high bit") {
    Rig rig;
    rig.set({one, one, one, one}, {one, zero, zero, zero});

    SECTION("zero") {
        rig.run(vsub);
        CHECK((rig.r.mac & mac_z_x) != 0);
        CHECK((rig.r.status & status_z) != 0);
    }
    SECTION("sign") {
        rig.set({minus_one, one, one, one}, {zero, zero, zero, zero});
        rig.run(vadd);
        CHECK((rig.r.mac & mac_s_x) != 0);
        CHECK((rig.r.status & status_s) != 0);
    }
}

TEST_CASE("overflow and underflow clamp and set flags") {
    Rig rig;

    SECTION("overflow") {
        rig.set({huge, one, one, one}, {huge, one, one, one});
        rig.run(vmul);
        CHECK(rig.r.vf[1][0] == largest);
        CHECK((rig.r.mac & mac_o_x) != 0);
        CHECK((rig.r.mac & mac_o_y) == 0);
        CHECK((rig.r.status & (status_o | sticky_o)) == (status_o | sticky_o));
    }
    SECTION("underflow") {
        rig.set({tiny, one, one, one}, {tiny, one, one, one});
        rig.run(vmul);
        CHECK(rig.r.vf[1][0] == zero);
        CHECK((rig.r.mac & mac_u_x) != 0);
        CHECK((rig.r.mac & mac_z_x) != 0);
        CHECK((rig.r.status & (status_u | sticky_u)) == (status_u | sticky_u));
    }
}

TEST_CASE("unselected lanes clear their MAC flags") {
    Rig rig;
    rig.r.mac = 0xFFFF;
    rig.set({one, one, one, one}, {one, one, one, one});

    rig.run(dest_of(vadd, 0b1000));

    CHECK(rig.r.mac == 0);
}

TEST_CASE("status bits fall but sticky bits stay") {
    Rig rig;
    rig.set({one, one, one, one}, {one, one, one, one});

    rig.run(vsub);
    CHECK((rig.r.status & (status_z | sticky_z)) == (status_z | sticky_z));

    rig.run(vadd);
    CHECK((rig.r.status & status_z) == 0);
    CHECK((rig.r.status & sticky_z) != 0);
}

TEST_CASE("a multiply-add's product only reaches the sticky flags") {
    Rig rig;
    rig.set({huge, huge, huge, huge}, {huge, huge, huge, huge});
    rig.r.acc = {largest, largest, largest, largest};

    rig.run(vmsub); // Fmax - Fmax is exactly zero, so the sum itself doesn't overflow

    CHECK((rig.r.status & status_o) == 0);
    CHECK((rig.r.status & sticky_o) != 0);
}

TEST_CASE("integer conversion scales by the fixed point") {
    Rig rig;
    rig.r.vf[2] = {3, 0xFFFFFFFF, 16, 0};

    rig.run(vitof0);
    CHECK(rig.r.vf[1] == VuVector{three, minus_one, 0x41800000, zero});

    rig.run(vitof4);
    CHECK(rig.r.vf[1][2] == one);

    rig.r.vf[2][0] = 0x8000;
    rig.run(vitof15);
    CHECK(rig.r.vf[1][0] == one);
}

TEST_CASE("float conversion truncates and saturates") {
    Rig rig;
    rig.r.vf[2] = {0x3FC00000, 0xBFC00000, huge, 0xFF000000}; // 1.5, -1.5, huge, -huge

    rig.run(vftoi0);
    CHECK(rig.r.vf[1] == VuVector{1, 0xFFFFFFFF, 0x7FFFFFFF, 0x80000000});

    rig.run(vftoi4);
    CHECK(rig.r.vf[1][0] == 24);
}

TEST_CASE("clip compares against the size of W") {
    Rig rig;
    rig.set({two, minus_two, one, zero}, {zero, zero, zero, minus_one});

    rig.run(vclipw);

    CHECK(rig.r.clipping == 0b00'10'01);
}

TEST_CASE("clip keeps four generations") {
    Rig rig;
    rig.r.clipping = 0xFFFFFF;
    rig.set({zero, zero, zero, zero}, {zero, zero, zero, one});

    rig.run(vclipw);

    CHECK(rig.r.clipping == 0xFFFFC0);
}

TEST_CASE("division results go to Q") {
    Rig rig;
    rig.set({six, zero, zero, zero}, {zero, two, zero, zero});

    rig.run(vdiv);

    CHECK(rig.r.q == three);
    CHECK((rig.r.status & status_d) == 0);
}

TEST_CASE("division by zero sets D and clamps") {
    Rig rig;
    rig.set({six, zero, zero, zero}, {});

    rig.run(vdiv);

    CHECK(rig.r.q == largest);
    CHECK((rig.r.status & (status_d | sticky_d)) == (status_d | sticky_d));
}

TEST_CASE("zero over zero sets I") {
    Rig rig;

    rig.run(vdiv);

    CHECK((rig.r.status & (status_i | sticky_i)) == (status_i | sticky_i));
}

TEST_CASE("square roots go to Q") {
    Rig rig;
    rig.set({one, zero, zero, zero}, {zero, four, zero, zero});

    rig.run(vsqrt);
    CHECK(rig.r.q == two);

    rig.run(vrsqrt);
    CHECK(rig.r.q == 0x3F000000);
}

TEST_CASE("a negative square root sets I") {
    Rig rig;
    rig.set({}, {zero, minus_one, zero, zero});

    rig.run(vsqrt);

    CHECK(rig.r.q == one);
    CHECK((rig.r.status & status_i) != 0);
}

TEST_CASE("the waitq instruction is accepted") {
    Rig rig;

    rig.run(vwaitq);
}

TEST_CASE("random values fall between one and two") {
    Rig rig;
    rig.r.vf[2][0] = 0x12345678;

    rig.run(vrinit);
    CHECK(rig.r.r == (0x12345678 & 0x7FFFFF));

    rig.run(vrget);
    CHECK(rig.r.vf[1][0] == (0x3F800000 | rig.r.r));

    const u32 before = rig.r.r;
    rig.run(vrnext);
    CHECK(rig.r.r != before);
    CHECK((rig.r.vf[1][3] & 0xFF800000) == 0x3F800000);
}

TEST_CASE("rxor mixes in the low 23 bits") {
    Rig rig;
    rig.r.r = 0x7FFFFF;
    rig.r.vf[2][0] = 0xFF800001;

    rig.run(vrxor);

    CHECK(rig.r.r == 0x7FFFFE);
}

TEST_CASE("unknown codes report themselves") {
    Rig rig;

    CHECK_FALSE(execute_vu_arithmetic(rig.unit, 0x4A000030));
}

namespace {

// Runs `raw` with fast floats, in the host mode they need, and puts exact floats back after.
void run_fast(Rig& rig, u32 raw) {
    use_exact_vu_floats(false);
    {
        const host_float::Ps2Rounding rounding;
        rig.run(raw);
    }
    use_exact_vu_floats(true);
}

} // namespace

TEST_CASE(
    "fast floats are within the last place of exact ones, with the same zero and sign flags") {
    std::mt19937 random{1};
    const auto value = [&] {
        // Exponents well inside the range, where neither path clamps or flushes.
        const auto exponent = static_cast<u32>(100 + random() % 55);
        return static_cast<u32>((random() & 0x80000000) | (exponent << 23) | (random() & 0x7FFFFF));
    };
    const u32 instructions[] = {vadd,  vsub,  vmul,  vmadd, vmsub, vaddx, vaddw,  vmulx,
                                vmuli, vmulq, vaddi, vaddq, vadda, vmula, vmsuba, vmaddax};

    for (int trial = 0; trial < 2000; ++trial) {
        const u32 raw = dest_of(instructions[trial % std::size(instructions)],
                                static_cast<u32>(1 + random() % 15));
        Rig exact;
        exact.set({value(), value(), value(), value()}, {value(), value(), value(), value()});
        exact.r.acc = {value(), value(), value(), value()};
        exact.r.i = value();
        exact.r.q = value();
        exact.r.vf[1] = {value(), value(), value(), value()};
        Rig fast;
        fast.r = exact.r;

        exact.run(raw);
        run_fast(fast, raw);

        INFO("instruction " << std::hex << raw);
        for (u32 lane = 0; lane < 4; ++lane) {
            for (const auto& [e, f] : {std::pair{exact.r.vf[1][lane], fast.r.vf[1][lane]},
                                       std::pair{exact.r.acc[lane], fast.r.acc[lane]}}) {
                const s64 distance = static_cast<s64>(e & 0x7FFFFFFF) - (f & 0x7FFFFFFF);
                const bool both_zero = (e & 0x7F800000) == 0 && (f & 0x7F800000) == 0;
                CHECK((both_zero || ((e ^ f) & 0x80000000) == 0));
                CHECK((both_zero || (distance >= -1 && distance <= 1)));
            }
        }
        CHECK((exact.r.mac & 0xFF) == (fast.r.mac & 0xFF)); // Zero and sign, for every lane
        CHECK((exact.r.status & 3) == (fast.r.status & 3));
    }
}

TEST_CASE("fast floats clamp, flush and flag as the PS2 does") {
#if !defined(__x86_64__)
    SKIP("Fast VU arithmetic is x86-64's alone; elsewhere it's the exact arithmetic");
#endif
    Rig rig;

    SECTION("an overflow clamps to the largest value, and flags it") {
        rig.set({huge, one, one, one}, {huge, one, one, one});
        run_fast(rig, dest_of(vmul, 8));
        CHECK(rig.r.vf[1][0] == 0x7F7FFFFF);
        CHECK((rig.r.mac & mac_o_x) != 0);
        CHECK((rig.r.status & status_o) != 0);
    }
    SECTION("exponent 255 is a large number, not infinity") {
        rig.set({0x7FFFFFFF, one, one, one}, {minus_one, one, one, one});
        run_fast(rig, dest_of(vmul, 8));
        CHECK(rig.r.vf[1][0] == 0xFF7FFFFF);
    }
    SECTION("an underflow gives zero, and flags it") {
        rig.set({tiny, one, one, one}, {tiny, one, one, one});
        run_fast(rig, dest_of(vmul, 8));
        CHECK((rig.r.vf[1][0] & 0x7FFFFFFF) == 0);
        CHECK((rig.r.mac & mac_u_x) != 0);
        CHECK((rig.r.mac & mac_z_x) != 0);
    }
    SECTION("an exact cancellation gives zero without underflowing") {
        rig.set({three, one, one, one}, {three, one, one, one});
        run_fast(rig, dest_of(vsub, 8));
        CHECK(rig.r.vf[1][0] == zero);
        CHECK((rig.r.mac & mac_z_x) != 0);
        CHECK((rig.r.mac & mac_u_x) == 0);
    }
}
