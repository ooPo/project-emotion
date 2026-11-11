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
    const GsShading shading = shading_of(triangle({{4 * 16, 0, 0}, {420 * 16, 0, 13}, {4 * 16, 32, 0}}));
    CHECK(steps(shading, 4, 150, 0) == std::vector<s32>{36, 76, 108, 140});
    CHECK(shading.at(0, 4, 0) == 0);
    CHECK(shading.at(1, 4, 0) == 254); // Green falls as red rises: 254 there on the console too
    CHECK(shading.at(2, 200, 1) == 0x40);
}

TEST_CASE("a triangle whose middle vertex is on the left is shaded as its mirror image") {
    // The left-pointing shape of scripts/gs-probe's bent-left-ramps: the GS works across it from
    // its long edge, on the right.
    const GsShading bent = shading_of(triangle({{72 * 16, 0, 2}, {8 * 16, 8 * 16, 0}, {424 * 16, 16 * 16, 13}}));
    CHECK(bent.mirrored == 1);
    const GsShading slanted = shading_of(triangle({{72 * 16, 0, 2}, {424 * 16, 0, 13}, {8 * 16, 16 * 16, 0}}));
    CHECK(slanted.mirrored == 0);
    CHECK(slanted.bottom_row == 1); // Its leftmost vertex isn't its top one
}
