#include "gs/interpolation.h"

#include <catch2/catch_test_macros.hpp>
#include <vector>

namespace {

GsPrimitive triangle(std::initializer_list<std::array<s32, 3>> corners) {
    GsPrimitive p{};
    p.type = GsPrimitiveType::Triangle;
    p.gouraud = true;
    u32 i = 0;
    for (const auto& [x, y, value] : corners) {
        GsVertex& v = p.vertices[i++];
        v.x = x;
        v.y = y;
        v.r = static_cast<u8>(value);
        v.g = static_cast<u8>(255 - value);
        v.b = 0x40;
        v.a = 0x80;
    }
    return p;
}

// Where a row's red goes up, from x up to `last`.
std::vector<s32> steps(const GsShading& shading, s32 first, s32 last, s32 y) {
    std::vector<s32> at;
    for (s32 x = first + 1; x <= last; ++x) {
        if (shading.at(0, x, y) != shading.at(0, x - 1, y)) {
            at.push_back(x);
        }
    }
    return at;
}

} // namespace

TEST_CASE("Gouraud colour steps where a PS2's does on a shallow ramp") {
    // scripts/gs-probe's shallow-ramps, its first band: red from 0 at x = 4 to 13 at x = 420,
    // two rows tall. On the console it goes up only at the starts of 8-pixel blocks counted
    // from x = 4, each a whole block late from the second on.
    const GsShading shading =
        shading_of(triangle({{4 * 16, 0, 0}, {420 * 16, 0, 13}, {4 * 16, 32, 0}}));
    CHECK(steps(shading, 4, 150, 0) == std::vector<s32>{36, 76, 108, 140});
    CHECK(shading.at(0, 4, 0) == 0);
    CHECK(shading.at(1, 4, 0) == 254); // Green falls as red rises: 254 there on the console too
    CHECK(shading.at(2, 200, 1) == 0x40);
}

TEST_CASE("a triangle whose middle vertex is on the left is shaded as its mirror image") {
    // The left-pointing shape of scripts/gs-probe's bent-left-ramps: the GS works across it from
    // its long edge, on the right.
    const GsShading bent =
        shading_of(triangle({{72 * 16, 0, 2}, {8 * 16, 8 * 16, 0}, {424 * 16, 16 * 16, 13}}));
    CHECK(bent.mirrored == 1);
    const GsShading slanted =
        shading_of(triangle({{72 * 16, 0, 2}, {424 * 16, 0, 13}, {8 * 16, 16 * 16, 0}}));
    CHECK(slanted.mirrored == 0);
    CHECK(slanted.bottom_row == 1); // Its leftmost vertex isn't its top one
}

// Gouraud lines a PS2 drew, from gs-probe's `gouraud-lines` and `steep-gouraud-lines` suites.
TEST_CASE("a Gouraud line steps its colour where a PS2's does") {
    const auto line = [](s32 x0, s32 y0, u32 c0, s32 x1, s32 y1, u32 c1) {
        GsPrimitive p{};
        p.type = GsPrimitiveType::Line;
        p.gouraud = true;
        const auto set = [](GsVertex& v, s32 x, s32 y, u32 c) {
            v.x = x, v.y = y;
            v.r = static_cast<u8>(c), v.g = static_cast<u8>(c >> 8);
            v.b = static_cast<u8>(c >> 16), v.a = static_cast<u8>(c >> 24);
        };
        set(p.vertices[0], x0, y0, c0);
        set(p.vertices[1], x1, y1, c1);
        return line_shading_of(p);
    };
    const auto colour = [](const GsShading& s, s32 x, s32 y) {
        return static_cast<u32>(s.at(0, x, y) | s.at(1, x, y) << 8 | s.at(2, x, y) << 16 |
                                s.at(3, x, y) << 24);
    };

    // Leftward, along a row: worked out as its mirror image.
    const GsShading left = line(835, 168, 0xcd22b2cd, 496, 146, 0xdb8f7f0c);
    const u32 row[] = {0xcd22b1cb, 0xcd28afc2, 0xce2dacb9, 0xcf32aab0, 0xcf37a8a7, 0xd03ca59d,
                       0xd041a394, 0xd146a08b, 0xd24c9e82, 0xd3519b79, 0xd3569970, 0xd45b9767};
    for (s32 i = 0; i < 12; ++i) {
        CHECK(colour(left, 52 - i, 10) == row[i]);
    }

    // Upward, down a column: pairs of rows anchored at the bottom one.
    const GsShading up = line(485, 939, 0x3c2f68d3, 374, 124, 0x65aece0a);
    const u32 column[] = {0x3c3069d0, 0x3d336bcc, 0x3e356dc8, 0x3e386fc4,
                          0x3f3a71c0, 0x403d73bc, 0x413f75b8, 0x424277b4};
    for (s32 i = 0; i < 8; ++i) {
        CHECK(colour(up, i < 6 ? 30 : 29, 58 - i) == column[i]);
    }

    // Starting inside a pixel's diamond past its sample point, the blocks start from that
    // pixel, which the line draws, and not from the next, the first it reaches.
    const GsShading inside = line(339, 1631, 0x744cb361, 6687, 1613, 0xe2494662);
    CHECK(colour(inside, 21, 102) == 0x734bb361);
    CHECK(colour(inside, 25, 102) == 0x744bb261);
    CHECK(colour(inside, 196, 101) == 0xa44a8261);
    // The same down a column: the row pairs go from the row whose diamond it starts in.
    const GsShading inside_up =
        line(409 * 16 + 14, 223 * 16 + 14, 0x64dde688, 403 * 16 + 7, 14 * 16 + 14, 0xf8aa3028);
    CHECK(colour(inside_up, 404, 23) == 0xf1ac372c);
    // As long across as down: coloured along the row, as a line longer across is.
    const GsShading diagonal = line(328 * 16, 120 * 16, 0x193cbe0d, 325 * 16, 123 * 16, 0x21cd68ef);
    CHECK(colour(diagonal, 328, 120) == 0x193cbd0d);
}

// A sprite of gs-probe's `game-primitives-2`: nothing is divided by its first vertex's Q, yet
// that Q, the largest of its values, sets the exponent they are all held at.
TEST_CASE("a sprite's first Q counts toward the exponent its S, T and Q are held at") {
    GsVertex a{}, b{};
    a.s = 0x3d96d3a0, a.t = 0x3efff480, a.q = 0x3f9fc40b; // Q of 1.248
    b.s = 0x3f0420b5, b.t = 0x3e40ec3a, b.q = 0x3f30eb6c; // Q of 0.691, S of 0.516
    CHECK(sprite_stq_exponent(a, b) == 0);
    a.q = b.q;
    CHECK(sprite_stq_exponent(a, b) == -1);
}

TEST_CASE("depth's 32-bit reciprocal is the console's, not the nearest") {
    // Asked of a PS2 (experiments/2026-12-03/depth-reciprocal): the first four are ramps of
    // the kept depth suites that rounding gets wrong, then areas either side of a bucket's centre,
    // centres themselves, a power of two and short areas.
    const std::pair<u64, u64> cases[] = {
        {383616u, 0xAEF006D6u},     {620256u, 0xD8640F44u},  {865424u, 0x9B16C797u},
        {253008u, 0x849F3CB2u},     {512896u, 0x82D7D077u},  {4206592u, 0xFF408F95u},
        {4222976u, 0xFE430AADu},    {4808704u, 0xDF4A9368u}, {6430720u, 0xA6F87FD7u},
        {4096u, 0x100000000u},      {3u, 0xAAAAAAABu},       {7u, 0x92492492u},
        {4294967295u, 0x80000001u},
    };
    for (const auto& [area, reciprocal] : cases) {
        CAPTURE(area);
        CHECK(depth_reciprocal(area) == reciprocal);
    }
}
