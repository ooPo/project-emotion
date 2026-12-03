#include "gs/coverage.h"
#include "gs/software_renderer.h"
#include "gs/vram.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <random>

// The GS charges guest time by covered_pixels(), so it must count exactly the pixels a renderer
// draws when nothing turns any away.

namespace {

constexpr u32 width = 640;
constexpr u32 height = 448;

GsPrimitive plain(GsPrimitiveType type) {
    GsPrimitive primitive{};
    primitive.type = type;
    primitive.frame = u64{width / 64} << 16; // CT32 at block 0, nothing masked
    primitive.zbuf = u64{1} << 32;           // Z writes off
    primitive.scissor = u64{width - 1} << 16 | u64{height - 1} << 48;
    return primitive;
}

u64 drawn_pixels(const GsPrimitive& primitive) {
    Vram vram;
    SoftwareRenderer{}.draw(primitive, vram, GsClut{});
    u64 count = 0;
    for (u32 y = 0; y < height; ++y) {
        for (u32 x = 0; x < width; ++x) {
            count += vram.read_pixel(Psm::Ct32, 0, width / 64, x, y) != 0 ? 1 : 0;
        }
    }
    return count;
}

GsVertex vertex(std::mt19937& random) {
    // Some way past every edge of the scissor, at any subpixel.
    GsVertex v{};
    v.x = static_cast<s32>(random() % ((width + 64) * 16)) - 32 * 16;
    v.y = static_cast<s32>(random() % ((height + 64) * 16)) - 32 * 16;
    v.r = 0xFF;
    v.a = 0x80;
    return v;
}

} // namespace

TEST_CASE("covered pixels are the pixels drawn") {
    const auto type = GENERATE(GsPrimitiveType::Triangle, GsPrimitiveType::Sprite,
                               GsPrimitiveType::Line, GsPrimitiveType::Point);
    std::mt19937 random{static_cast<u32>(type) + 1};
    for (int i = 0; i < 40; ++i) {
        GsPrimitive primitive = plain(type);
        for (GsVertex& v : primitive.vertices) {
            v = vertex(random);
        }
        if (i % 4 == 0) {
            // Small ones, as most are, whose edges cross few pixel centres.
            for (GsVertex& v : primitive.vertices) {
                v.x = primitive.vertices[0].x + static_cast<s32>(random() % 64);
                v.y = primitive.vertices[0].y + static_cast<s32>(random() % 64);
            }
        }
        INFO("primitive " << i);
        CHECK(covered_pixels(primitive) == drawn_pixels(primitive));
    }
}

TEST_CASE("triangles sharing an edge cover each pixel once") {
    GsPrimitive first = plain(GsPrimitiveType::Triangle);
    GsPrimitive second = first;
    const auto at = [](s32 x, s32 y) {
        GsVertex v{};
        v.x = x * 16;
        v.y = y * 16;
        return v;
    };
    first.vertices = {at(10, 10), at(110, 10), at(10, 90)};
    second.vertices = {at(110, 10), at(110, 90), at(10, 90)};
    CHECK(covered_pixels(first) + covered_pixels(second) == 100 * 80);
}

// Lines a PS2 drew, from gs-probe's `lines` and `primitive-kinds` suites: the pixels it covered.
TEST_CASE("a line covers the pixels a PS2's does") {
    const auto pixels_of = [](s32 x0, s32 y0, s32 x1, s32 y1) {
        GsVertex a{};
        GsVertex b{};
        a.x = x0, a.y = y0, b.x = x1, b.y = y1;
        const GsLine line = GsLine::of(a, b);
        std::vector<std::array<s32, 2>> covered;
        for (s32 c = line.first; c <= line.last; ++c) {
            if (const auto pixel = line.pixel(c)) {
                covered.push_back(*pixel);
            }
        }
        std::ranges::sort(covered);
        return covered;
    };
    using Pixels = std::vector<std::array<s32, 2>>;

    // Down and right, from and to halves: x is the nearest to the line on each row.
    CHECK(pixels_of(1352, 104, 1512, 296) == Pixels{{85, 7},
                                                    {86, 8},
                                                    {87, 9},
                                                    {87, 10},
                                                    {88, 11},
                                                    {89, 12},
                                                    {90, 13},
                                                    {91, 14},
                                                    {92, 15},
                                                    {92, 16},
                                                    {93, 17},
                                                    {94, 18}});
    // Up: the same, from the other end, which isn't drawn.
    CHECK(pixels_of(7832, 1464, 7736, 1176) == Pixels{{484, 74},
                                                      {484, 75},
                                                      {484, 76},
                                                      {485, 77},
                                                      {485, 78},
                                                      {485, 79},
                                                      {486, 80},
                                                      {486, 81},
                                                      {486, 82},
                                                      {487, 83},
                                                      {487, 84},
                                                      {487, 85},
                                                      {488, 86},
                                                      {488, 87},
                                                      {488, 88},
                                                      {489, 89},
                                                      {489, 90},
                                                      {489, 91}});
    // A start inside a pixel's diamond draws it, though the line moves away from its column.
    CHECK(pixels_of(7732, 1614, 8144, 1761).front() == std::array<s32, 2>{483, 101});
    // A start just outside one doesn't.
    CHECK(pixels_of(6771, 1127, 7084, 1306).front() == std::array<s32, 2>{424, 71});
    // On a diamond's edge, a line longer across than down has the upper edges inside and the
    // lower outside; one longer down has the left inside and the right outside
    // (experiments/2026-12-03/line-ends/edges.py, and gs-probe's lines-2 and primitive-kinds).
    CHECK(pixels_of(161 * 16 + 4, 133 * 16 + 12, 172 * 16 + 13, 135 * 16).front() ==
          std::array<s32, 2>{161, 134}); // Starts on the upper right edge, short of 161
    CHECK(pixels_of(100 * 16 + 2, 50 * 16 + 6, 125 * 16, 39 * 16).front() ==
          std::array<s32, 2>{101, 50}); // Starts on the lower right edge
    CHECK(pixels_of(411 * 16 + 5, 214 * 16 + 9, 387 * 16 + 11, 209 * 16 + 3).front() ==
          std::array<s32, 2>{388, 209}); // Ends on the lower left edge, outside, so it's drawn
    CHECK(pixels_of(100 * 16 + 4, 50 * 16 - 4, 108 * 16, 39 * 16).front() !=
          std::array<s32, 2>{100, 50}); // Longer down, starting on the upper right edge: outside
}
