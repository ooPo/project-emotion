#include "gs/gs.h"

#include <catch2/catch_test_macros.hpp>
#include <initializer_list>
#include <memory>

// Expected pixels come from the rules in the GS User's Manual.

namespace {

constexpr u32 red = 0x800000FF;
constexpr u32 green = 0x8000FF00;
constexpr u32 blue = 0x80FF0000;
constexpr u32 white = 0x80FFFFFF;
constexpr u32 clear = 0;

constexpr u64 prim_point = 0;
constexpr u64 prim_line = 1;
constexpr u64 prim_line_strip = 2;
constexpr u64 prim_triangle = 3;
constexpr u64 prim_strip = 4;
constexpr u64 prim_fan = 5;
constexpr u64 prim_sprite = 6;

constexpr u64 attr_gouraud = 1u << 3;
constexpr u64 attr_texture = 1u << 4;
constexpr u64 attr_fog = 1u << 5;
constexpr u64 attr_blend = 1u << 6;
constexpr u64 attr_uv = 1u << 8;
constexpr u64 attr_context2 = 1u << 9;

constexpr u32 texture_base = 0x1000;
constexpr u32 clut_base = 0x2000;
constexpr u32 z_page = 0x100;

constexpr u64 test_z_always = (u64{1} << 16) | (u64{1} << 17);
constexpr u64 test_z_gequal = (u64{1} << 16) | (u64{2} << 17);
constexpr u64 test_z_greater = (u64{1} << 16) | (u64{3} << 17);

class Rig {
public:
    Rig() {
        for (const u32 context : {0u, 1u}) {
            set(Gs::reg_frame_1 + context, u64{1} << 16); // PSMCT32, 64 pixels wide
            set(Gs::reg_scissor_1 + context, u64{63} << 16 | (u64{63} << 48));
            set(Gs::reg_zbuf_1 + context, u64{z_page} | (u64{1} << 32)); // Z32, unwritten
        }
    }

    void set(u32 reg, u64 value) { gs.write_register(static_cast<u8>(reg), value); }

    void color(u32 rgba, u32 q = 0x3F800000) { set(Gs::reg_rgbaq, u64{rgba} | (u64{q} << 32)); }

    // Vertices are in pixels, or sixteenths with vertex16.
    void vertex16(s32 x, s32 y, u32 z = 0) {
        set(Gs::reg_xyz2,
            u64{static_cast<u32>(x)} | (u64{static_cast<u32>(y)} << 16) | (u64{z} << 32));
    }

    void vertex(s32 x, s32 y, u32 z = 0) { vertex16(x * 16, y * 16, z); }

    void texel_position(u32 u, u32 v) { set(Gs::reg_uv, (u64{v * 16} << 16) | (u * 16)); }

    u32 pixel(u32 x, u32 y) { return gs.vram().read_pixel(Psm::Ct32, 0, 1, x, y); }

    u32 stored_z(u32 x, u32 y) { return gs.vram().read_pixel(Psm::Z32, z_page * 32, 1, x, y); }

    void draw_sprite(s32 x0, s32 y0, s32 x1, s32 y1, u32 rgba, u32 z = 0) {
        set(Gs::reg_prim, prim_sprite);
        color(rgba);
        vertex(x0, y0, z);
        vertex(x1, y1, z);
    }

    void set_texture(Psm psm, u32 log_width, u32 log_height, u64 extra = 0) {
        set(Gs::reg_tex0_1, u64{texture_base} | (u64{1} << 14) | (u64{static_cast<u8>(psm)} << 20) |
                                (u64{log_width} << 26) | (u64{log_height} << 30) | extra);
    }

    void put_texel(Psm psm, u32 x, u32 y, u32 value) {
        gs.vram().write_pixel(psm, texture_base, 1, x, y, value);
    }

    int count_pixels(u32 value) {
        int count = 0;
        for (u32 y = 0; y < 64; ++y) {
            for (u32 x = 0; x < 64; ++x) {
                count += pixel(x, y) == value ? 1 : 0;
            }
        }
        return count;
    }

    Scheduler scheduler;
    Gs gs{scheduler};
};

} // namespace

// The depth test on, always passing: with it off (ZTE 0), a PS2 writes no Z.
constexpr u64 depth_always = (1u << 16) | (1u << 17);

TEST_CASE("a point draws one pixel") {
    Rig rig;
    rig.set(Gs::reg_prim, prim_point);
    rig.color(red);

    rig.vertex(5, 6);

    CHECK(rig.pixel(5, 6) == red);
    CHECK(rig.count_pixels(red) == 1);
}

TEST_CASE("a point rounds to the nearest pixel") {
    Rig rig;
    rig.set(Gs::reg_prim, prim_point);
    rig.color(red);

    rig.vertex16(5 * 16 + 9, 6 * 16 + 7);

    CHECK(rig.pixel(6, 6) == red);
}

TEST_CASE("a line draws its start point but not its end") {
    Rig rig;
    rig.set(Gs::reg_prim, prim_line);
    rig.color(red);

    rig.vertex(2, 3);
    rig.vertex(6, 3);

    CHECK(rig.pixel(2, 3) == red);
    CHECK(rig.pixel(5, 3) == red);
    CHECK(rig.pixel(6, 3) == clear);
    CHECK(rig.count_pixels(red) == 4);
}

TEST_CASE("a line strip joins without drawing shared points twice") {
    Rig rig;
    rig.set(Gs::reg_prim, prim_line_strip | attr_blend);
    rig.set(Gs::reg_alpha_1, 0x82 | (u64{0x80} << 32) | (2u << 4) | (1u << 6)); // Additive
    rig.color(0x80100000);

    rig.vertex(2, 2);
    rig.vertex(6, 2);
    rig.vertex(6, 6);

    CHECK(rig.pixel(6, 2) != clear);
    CHECK(rig.pixel(6, 5) == rig.pixel(6, 2));
    CHECK(rig.pixel(6, 6) == clear);
}

TEST_CASE("a sprite leaves out its right and bottom edges") {
    Rig rig;

    rig.draw_sprite(2, 3, 6, 5, red);

    CHECK(rig.pixel(2, 3) == red);
    CHECK(rig.pixel(5, 4) == red);
    CHECK(rig.pixel(6, 3) == clear);
    CHECK(rig.pixel(2, 5) == clear);
    CHECK(rig.count_pixels(red) == 8);
}

TEST_CASE("a sprite's corners can come in any order") {
    Rig rig;

    rig.draw_sprite(6, 5, 2, 3, red);

    CHECK(rig.count_pixels(red) == 8);
}

TEST_CASE("fractional sprite edges round up to the next pixel") {
    Rig rig;
    rig.set(Gs::reg_prim, prim_sprite);
    rig.color(red);

    rig.vertex16(2 * 16 + 1, 2 * 16 + 1);
    rig.vertex16(4 * 16 + 1, 4 * 16 + 1);

    CHECK(rig.pixel(2, 2) == clear);
    CHECK(rig.pixel(3, 3) == red);
    CHECK(rig.pixel(4, 4) == red);
    CHECK(rig.count_pixels(red) == 4);
}

TEST_CASE("sprite colour and depth come from the last vertex") {
    Rig rig;
    rig.set(Gs::reg_prim, prim_sprite);
    rig.set(Gs::reg_zbuf_1, u64{z_page});
    rig.set(Gs::reg_test_1, depth_always);

    rig.color(red);
    rig.vertex(0, 0, 100);
    rig.color(green);
    rig.vertex(2, 2, 200);

    CHECK(rig.pixel(0, 0) == green);
    CHECK(rig.stored_z(0, 0) == 200);
}

TEST_CASE("a right triangle covers the expected pixels") {
    Rig rig;
    rig.set(Gs::reg_prim, prim_triangle);
    rig.color(red);

    rig.vertex(0, 0);
    rig.vertex(4, 0);
    rig.vertex(0, 4);

    CHECK(rig.pixel(0, 0) == red);
    CHECK(rig.pixel(3, 0) == red);
    CHECK(rig.pixel(0, 3) == red);
    CHECK(rig.pixel(4, 0) == clear);
    CHECK(rig.pixel(0, 4) == clear);
    CHECK(rig.pixel(2, 2) == clear); // On the hypotenuse, a right-hand edge
    CHECK(rig.count_pixels(red) == 10);
}

TEST_CASE("winding doesn't change a triangle") {
    Rig rig;
    rig.set(Gs::reg_prim, prim_triangle);
    rig.color(red);

    rig.vertex(0, 0);
    rig.vertex(0, 4);
    rig.vertex(4, 0);

    CHECK(rig.count_pixels(red) == 10);
}

TEST_CASE("triangles sharing an edge leave no gap or overlap") {
    Rig rig;
    rig.set(Gs::reg_prim, prim_triangle | attr_blend);
    rig.set(Gs::reg_alpha_1, (2u << 2) | (2u << 4) | (1u << 6) | (u64{0x80} << 32)); // Additive
    rig.color(0x80404040);

    rig.vertex16(3, 5);
    rig.vertex16(300, 40);
    rig.vertex16(90, 317);

    rig.vertex16(300, 40);
    rig.vertex16(350, 330);
    rig.vertex16(90, 317);

    for (u32 y = 0; y < 22; ++y) {
        for (u32 x = 0; x < 22; ++x) {
            const u32 value = rig.pixel(x, y) & 0xFF;
            CHECK((value == 0 || value == 0x40));
        }
    }
}

TEST_CASE("a degenerate triangle draws nothing") {
    Rig rig;
    rig.set(Gs::reg_prim, prim_triangle);
    rig.color(red);

    rig.vertex(0, 0);
    rig.vertex(4, 4);
    rig.vertex(8, 8);

    CHECK(rig.count_pixels(red) == 0);
}

TEST_CASE("a triangle strip reuses the last two vertices") {
    Rig rig;
    rig.set(Gs::reg_prim, prim_strip);
    rig.color(red);

    rig.vertex(0, 0);
    rig.vertex(4, 0);
    rig.vertex(0, 4);
    rig.vertex(4, 4);

    CHECK(rig.count_pixels(red) == 16);
}

TEST_CASE("a triangle fan reuses the first and last vertices") {
    Rig rig;
    rig.set(Gs::reg_prim, prim_fan);
    rig.color(red);

    rig.vertex(0, 0);
    rig.vertex(4, 0);
    rig.vertex(4, 4);
    rig.vertex(0, 4);

    CHECK(rig.count_pixels(red) == 16);
}

TEST_CASE("XYZ3 feeds the queue without drawing") {
    Rig rig;
    rig.set(Gs::reg_prim, prim_strip);
    rig.color(red);

    const auto no_draw = [&](s32 x, s32 y) {
        rig.set(Gs::reg_xyz3,
                u64{static_cast<u32>(x * 16)} | (u64{static_cast<u32>(y * 16)} << 16));
    };

    no_draw(0, 0);
    no_draw(4, 0);
    no_draw(0, 4);
    CHECK(rig.count_pixels(red) == 0);

    rig.vertex(4, 4);
    CHECK(rig.count_pixels(red) == 6);
}

TEST_CASE("writing PRIM clears the vertex queue") {
    Rig rig;
    rig.set(Gs::reg_prim, prim_triangle);
    rig.color(red);

    rig.vertex(0, 0);
    rig.vertex(4, 0);
    rig.set(Gs::reg_prim, prim_triangle);
    rig.vertex(0, 4);

    CHECK(rig.count_pixels(red) == 0);
}

TEST_CASE("flat shading uses the last vertex's colour") {
    Rig rig;
    rig.set(Gs::reg_prim, prim_triangle);

    rig.color(red);
    rig.vertex(0, 0);
    rig.color(green);
    rig.vertex(8, 0);
    rig.color(blue);
    rig.vertex(0, 8);

    CHECK(rig.pixel(1, 1) == blue);
}

TEST_CASE("Gouraud shading interpolates across a triangle") {
    Rig rig;
    rig.set(Gs::reg_prim, prim_triangle | attr_gouraud);

    rig.color(0x80000000);
    rig.vertex(0, 0);
    rig.color(0x800000FF);
    rig.vertex(16, 0);
    rig.color(0x80000000);
    rig.vertex(0, 16);

    CHECK((rig.pixel(0, 0) & 0xFF) == 0);
    CHECK((rig.pixel(8, 0) & 0xFF) == 127);
    CHECK((rig.pixel(4, 4) & 0xFF) == 63);
}

TEST_CASE("winding doesn't change Gouraud colours") {
    Rig rig;
    rig.set(Gs::reg_prim, prim_triangle | attr_gouraud);

    rig.color(0x80000000);
    rig.vertex(0, 0);
    rig.color(0x80000000);
    rig.vertex(0, 16);
    rig.color(0x800000FF);
    rig.vertex(16, 0);

    CHECK((rig.pixel(8, 0) & 0xFF) == 127);
}

TEST_CASE("Gouraud lines interpolate") {
    Rig rig;
    rig.set(Gs::reg_prim, prim_line | attr_gouraud);

    rig.color(0x80000000);
    rig.vertex(0, 0);
    rig.color(0x800000FF);
    rig.vertex(16, 0);

    CHECK((rig.pixel(8, 0) & 0xFF) == 127);
}

TEST_CASE("XYOFFSET moves vertices") {
    Rig rig;
    rig.set(Gs::reg_xyoffset_1, u64{100 * 16} | (u64{200 * 16} << 32));
    rig.set(Gs::reg_prim, prim_point);
    rig.color(red);

    rig.vertex(105, 206);

    CHECK(rig.pixel(5, 6) == red);
}

TEST_CASE("scissor clips every primitive") {
    Rig rig;
    rig.set(Gs::reg_scissor_1, 2 | (u64{3} << 16) | (u64{2} << 32) | (u64{3} << 48));

    rig.draw_sprite(0, 0, 10, 10, red);
    CHECK(rig.count_pixels(red) == 4);
    CHECK(rig.pixel(2, 2) == red);
    CHECK(rig.pixel(3, 3) == red);
}

TEST_CASE("context 2 selects its own registers") {
    Rig rig;
    rig.set(Gs::reg_frame_1 + 1, (u64{1} << 16) | 2); // Page 2
    rig.set(Gs::reg_prim, prim_point | attr_context2);
    rig.color(red);

    rig.vertex(1, 1);

    CHECK(rig.pixel(1, 1) == clear);
    CHECK(rig.gs.vram().read_pixel(Psm::Ct32, 2 * 32, 1, 1, 1) == red);
}

TEST_CASE("PRMODE overrides PRIM's attributes when PRMODECONT is clear") {
    Rig rig;
    rig.set(Gs::reg_prmodecont, 0);
    rig.set(Gs::reg_prmode, attr_context2);
    rig.set(Gs::reg_frame_1 + 1, (u64{1} << 16) | 2);
    rig.set(Gs::reg_prim, prim_point);
    rig.color(red);

    rig.vertex(1, 1);

    CHECK(rig.gs.vram().read_pixel(Psm::Ct32, 2 * 32, 1, 1, 1) == red);
}

TEST_CASE("16-bit framebuffers pack colour") {
    Rig rig;
    rig.set(Gs::reg_frame_1, (u64{1} << 16) | (u64{0x02} << 24));

    rig.draw_sprite(0, 0, 1, 1, 0x80FF0000);

    CHECK(rig.gs.vram().read_pixel(Psm::Ct16, 0, 1, 0, 0) == (0x8000 | (0x1F << 10)));
}

TEST_CASE("FBMASK protects bits") {
    Rig rig;
    rig.set(Gs::reg_frame_1, (u64{1} << 16) | (u64{0x000000FF} << 32));
    rig.draw_sprite(0, 0, 1, 1, 0x80FFFFFF);

    CHECK(rig.pixel(0, 0) == 0x80FFFF00);
}

TEST_CASE("depth tests compare with the stored value") {
    Rig rig;
    rig.set(Gs::reg_zbuf_1, u64{z_page});

    rig.set(Gs::reg_test_1, test_z_always);
    rig.draw_sprite(0, 0, 4, 4, red, 100);
    CHECK(rig.stored_z(0, 0) == 100);

    SECTION("GEQUAL passes on a tie") {
        rig.set(Gs::reg_test_1, test_z_gequal);
        rig.draw_sprite(0, 0, 4, 4, green, 100);
        CHECK(rig.pixel(0, 0) == green);
    }
    SECTION("GREATER fails on a tie") {
        rig.set(Gs::reg_test_1, test_z_greater);
        rig.draw_sprite(0, 0, 4, 4, green, 100);
        CHECK(rig.pixel(0, 0) == red);
    }
    SECTION("a smaller Z fails") {
        rig.set(Gs::reg_test_1, test_z_gequal);
        rig.draw_sprite(0, 0, 4, 4, green, 99);
        CHECK(rig.pixel(0, 0) == red);
        CHECK(rig.stored_z(0, 0) == 100);
    }
    SECTION("NEVER always fails") {
        rig.set(Gs::reg_test_1, u64{1} << 16);
        rig.draw_sprite(0, 0, 4, 4, green, 200);
        CHECK(rig.pixel(0, 0) == red);
    }
}

TEST_CASE("ZMSK stops depth writes") {
    Rig rig;
    rig.set(Gs::reg_test_1, test_z_always);

    rig.draw_sprite(0, 0, 1, 1, red, 100);

    CHECK(rig.pixel(0, 0) == red);
    CHECK(rig.stored_z(0, 0) == 0);
}

TEST_CASE("Z interpolates across a triangle") {
    Rig rig;
    rig.set(Gs::reg_zbuf_1, u64{z_page});
    rig.set(Gs::reg_test_1, depth_always);
    rig.set(Gs::reg_prim, prim_triangle);
    rig.color(red);

    rig.vertex(0, 0, 0);
    rig.vertex(16, 0, 1600);
    rig.vertex(0, 16, 0);

    CHECK(rig.stored_z(8, 0) == 800);
}

TEST_CASE("16-bit depth clamps to its range") {
    Rig rig;
    rig.set(Gs::reg_zbuf_1, u64{z_page} | (u64{0x2} << 24));
    rig.set(Gs::reg_test_1, depth_always);

    rig.draw_sprite(0, 0, 1, 1, red, 0x123456);

    CHECK(rig.gs.vram().read_pixel(Psm::Z16, z_page * 32, 1, 0, 0) == 0xFFFF);
}

TEST_CASE("alpha test failure follows AFAIL") {
    Rig rig;
    rig.set(Gs::reg_zbuf_1, u64{z_page});

    constexpr u64 alpha_never = 1;

    SECTION("KEEP writes nothing") {
        rig.set(Gs::reg_test_1, alpha_never);
        rig.draw_sprite(0, 0, 1, 1, red, 5);
        CHECK(rig.pixel(0, 0) == clear);
        CHECK(rig.stored_z(0, 0) == 0);
    }
    SECTION("FB_ONLY writes colour") {
        rig.set(Gs::reg_test_1, alpha_never | (1u << 12));
        rig.draw_sprite(0, 0, 1, 1, red, 5);
        CHECK(rig.pixel(0, 0) == red);
        CHECK(rig.stored_z(0, 0) == 0);
    }
    SECTION("ZB_ONLY writes depth") {
        rig.set(Gs::reg_test_1, alpha_never | (2u << 12) | depth_always);
        rig.draw_sprite(0, 0, 1, 1, red, 5);
        CHECK(rig.pixel(0, 0) == clear);
        CHECK(rig.stored_z(0, 0) == 5);
    }
    SECTION("RGB_ONLY keeps destination alpha") {
        rig.set(Gs::reg_test_1, alpha_never | (3u << 12));
        rig.draw_sprite(0, 0, 1, 1, red, 5);
        CHECK(rig.pixel(0, 0) == 0x000000FF);
        CHECK(rig.stored_z(0, 0) == 0);
    }
}

TEST_CASE("alpha test methods compare with AREF") {
    Rig rig;

    const auto passes = [&](u64 method, u32 alpha) {
        rig.gs.vram().write_pixel(Psm::Ct32, 0, 1, 0, 0, 0);
        rig.set(Gs::reg_test_1, 1 | (method << 1) | (u64{0x40} << 4));
        rig.draw_sprite(0, 0, 1, 1, (alpha << 24) | 1);
        return rig.pixel(0, 0) != 0;
    };

    CHECK(passes(2, 0x3F));
    CHECK_FALSE(passes(2, 0x40));
    CHECK(passes(3, 0x40));
    CHECK(passes(4, 0x40));
    CHECK_FALSE(passes(4, 0x41));
    CHECK(passes(5, 0x40));
    CHECK(passes(6, 0x41));
    CHECK_FALSE(passes(6, 0x40));
    CHECK(passes(7, 0x41));
    CHECK_FALSE(passes(7, 0x40));
}

TEST_CASE("destination alpha test reads the frame's top alpha bit") {
    Rig rig;
    rig.gs.vram().write_pixel(Psm::Ct32, 0, 1, 0, 0, 0x80000000);
    rig.gs.vram().write_pixel(Psm::Ct32, 0, 1, 1, 0, 0x00000000);

    SECTION("zero passes") {
        rig.set(Gs::reg_test_1, u64{1} << 14);
        rig.draw_sprite(0, 0, 2, 1, red);
        CHECK(rig.pixel(0, 0) == 0x80000000);
        CHECK(rig.pixel(1, 0) == red);
    }
    SECTION("one passes") {
        rig.set(Gs::reg_test_1, (u64{1} << 14) | (u64{1} << 15));
        rig.draw_sprite(0, 0, 2, 1, red);
        CHECK(rig.pixel(0, 0) == red);
        CHECK(rig.pixel(1, 0) == 0);
    }
}

namespace {

constexpr u64 blend_mode(u64 a, u64 b, u64 c, u64 d, u64 fix = 0) {
    return a | (b << 2) | (c << 4) | (d << 6) | (fix << 32);
}

constexpr u64 source = 0;
constexpr u64 destination = 1;
constexpr u64 zero = 2;
constexpr u64 fixed = 2;

} // namespace

TEST_CASE("blending evaluates ((A - B) * C >> 7) + D") {
    Rig rig;
    rig.gs.vram().write_pixel(Psm::Ct32, 0, 1, 0, 0, 0x80000020);
    rig.set(Gs::reg_prim, prim_point | attr_blend);

    SECTION("a classic half blend") {
        rig.set(Gs::reg_alpha_1, blend_mode(source, destination, source, destination));
        rig.color(0x40000060); // Alpha 0x40 is one half
        rig.vertex(0, 0);
        CHECK((rig.pixel(0, 0) & 0xFF) == 0x40);
    }
    SECTION("additive with a fixed amount") {
        rig.set(Gs::reg_alpha_1, blend_mode(source, zero, fixed, destination, 0x80));
        rig.color(0x00000010);
        rig.vertex(0, 0);
        CHECK((rig.pixel(0, 0) & 0xFF) == 0x30);
    }
    SECTION("subtractive") {
        rig.set(Gs::reg_alpha_1, blend_mode(zero, source, fixed, destination, 0x80));
        rig.color(0x00000010);
        rig.vertex(0, 0);
        CHECK((rig.pixel(0, 0) & 0xFF) == 0x10);
    }
    SECTION("destination alpha") {
        rig.gs.vram().write_pixel(Psm::Ct32, 0, 1, 0, 0, 0x40000020);
        rig.set(Gs::reg_alpha_1, blend_mode(source, zero, destination, zero));
        rig.color(0x00000040);
        rig.vertex(0, 0);
        CHECK((rig.pixel(0, 0) & 0xFF) == 0x20);
    }
}

TEST_CASE("COLCLAMP clamps or wraps") {
    Rig rig;
    rig.gs.vram().write_pixel(Psm::Ct32, 0, 1, 0, 0, 0x800000F0);
    rig.set(Gs::reg_alpha_1, blend_mode(source, zero, fixed, destination, 0x80));
    rig.set(Gs::reg_prim, prim_point | attr_blend);
    rig.color(0x00000020);

    SECTION("clamped") {
        rig.set(Gs::reg_colclamp, 1);
        rig.vertex(0, 0);
        CHECK((rig.pixel(0, 0) & 0xFF) == 0xFF);
    }
    SECTION("wrapped") {
        rig.set(Gs::reg_colclamp, 0);
        rig.vertex(0, 0);
        CHECK((rig.pixel(0, 0) & 0xFF) == 0x10);
    }
}

TEST_CASE("PABE only blends pixels with the top alpha bit set") {
    Rig rig;
    rig.gs.vram().write_pixel(Psm::Ct32, 0, 1, 0, 0, 0x80000010);
    rig.set(Gs::reg_alpha_1, blend_mode(source, zero, fixed, destination, 0x80));
    rig.set(Gs::reg_pabe, 1);
    rig.set(Gs::reg_prim, prim_point | attr_blend);

    rig.color(0x7F000020);
    rig.vertex(0, 0);

    CHECK((rig.pixel(0, 0) & 0xFF) == 0x20);
}

TEST_CASE("FBA sets the top alpha bit on write") {
    Rig rig;
    rig.set(Gs::reg_fba_1, 1);

    rig.draw_sprite(0, 0, 1, 1, 0x000000FF);

    CHECK(rig.pixel(0, 0) == red);
}

TEST_CASE("dithering offsets 16-bit colour") {
    Rig rig;
    rig.set(Gs::reg_frame_1, (u64{1} << 16) | (u64{0x02} << 24));
    rig.set(Gs::reg_colclamp, 1);
    rig.set(Gs::reg_dthe, 1);
    rig.set(Gs::reg_dimx, 3); // Adds 3 at (0,0) only

    rig.set(Gs::reg_prim, prim_sprite);
    rig.color(0x80000085);
    rig.vertex(0, 0);
    rig.vertex(2, 1);

    CHECK((rig.gs.vram().read_pixel(Psm::Ct16, 0, 1, 0, 0) & 0x1F) == 0x88 >> 3);
    CHECK((rig.gs.vram().read_pixel(Psm::Ct16, 0, 1, 1, 0) & 0x1F) == 0x85 >> 3);
}

TEST_CASE("fog blends toward FOGCOL") {
    Rig rig;
    rig.set(Gs::reg_fogcol, 0xFF);
    rig.set(Gs::reg_prim, prim_point | attr_fog);
    rig.color(0x80000000);

    rig.set(Gs::reg_xyzf2, u64{0x80} << 56);

    // As measured on a PS2: the fog colour weighs 256 - F.
    CHECK((rig.pixel(0, 0) & 0xFF) == ((256 - 0x80) * 0xFF >> 8));
}

TEST_CASE("SCANMSK skips alternate lines") {
    Rig rig;
    rig.set(Gs::reg_scanmsk, 2);

    rig.draw_sprite(0, 0, 1, 4, red);

    CHECK(rig.pixel(0, 0) == clear);
    CHECK(rig.pixel(0, 1) == red);
    CHECK(rig.pixel(0, 2) == clear);
}

namespace {

constexpr u64 tcc_rgba = u64{1} << 34;
constexpr u64 tfx_decal = u64{1} << 35;
constexpr u64 tfx_highlight = u64{2} << 35;
constexpr u64 tfx_highlight2 = u64{3} << 35;

void textured_sprite(Rig& rig, u32 u0, u32 v0, u32 u1, u32 v1, s32 size = 2, u64 extra_attrs = 0) {
    rig.set(Gs::reg_prim, prim_sprite | attr_texture | attr_uv | extra_attrs);
    rig.texel_position(u0, v0);
    rig.vertex(0, 0);
    rig.texel_position(u1, v1);
    rig.vertex(size, size);
}

} // namespace

TEST_CASE("decal copies texels with UV coordinates") {
    Rig rig;
    rig.put_texel(Psm::Ct32, 0, 0, red);
    rig.put_texel(Psm::Ct32, 1, 0, green);
    rig.put_texel(Psm::Ct32, 0, 1, blue);
    rig.put_texel(Psm::Ct32, 1, 1, white);
    rig.set_texture(Psm::Ct32, 3, 3, tfx_decal | tcc_rgba);
    rig.color(0);

    textured_sprite(rig, 0, 0, 2, 2);

    CHECK(rig.pixel(0, 0) == red);
    CHECK(rig.pixel(1, 0) == green);
    CHECK(rig.pixel(0, 1) == blue);
    CHECK(rig.pixel(1, 1) == white);
}

TEST_CASE("modulate multiplies by the vertex colour") {
    Rig rig;
    rig.put_texel(Psm::Ct32, 0, 0, 0x80804020);
    rig.set_texture(Psm::Ct32, 3, 3, tcc_rgba);
    rig.color(0x80404040);

    textured_sprite(rig, 0, 0, 1, 1, 1);

    CHECK(rig.pixel(0, 0) == 0x80402010);
}

TEST_CASE("TCC chooses where alpha comes from") {
    Rig rig;
    rig.put_texel(Psm::Ct32, 0, 0, 0x20FFFFFF);
    rig.color(0x10808080);

    SECTION("vertex alpha") {
        rig.set_texture(Psm::Ct32, 3, 3, tfx_decal);
        textured_sprite(rig, 0, 0, 1, 1, 1);
        CHECK(rig.pixel(0, 0) >> 24 == 0x10);
    }
    SECTION("texture alpha") {
        rig.set_texture(Psm::Ct32, 3, 3, tfx_decal | tcc_rgba);
        textured_sprite(rig, 0, 0, 1, 1, 1);
        CHECK(rig.pixel(0, 0) >> 24 == 0x20);
    }
}

TEST_CASE("highlight adds vertex alpha") {
    Rig rig;
    rig.put_texel(Psm::Ct32, 0, 0, 0x20404040);
    rig.color(0x10808080);

    SECTION("highlight sums alpha") {
        rig.set_texture(Psm::Ct32, 3, 3, tfx_highlight | tcc_rgba);
        textured_sprite(rig, 0, 0, 1, 1, 1);
        CHECK(rig.pixel(0, 0) == 0x30505050);
    }
    SECTION("highlight2 keeps texture alpha") {
        rig.set_texture(Psm::Ct32, 3, 3, tfx_highlight2 | tcc_rgba);
        textured_sprite(rig, 0, 0, 1, 1, 1);
        CHECK(rig.pixel(0, 0) == 0x20505050);
    }
}

TEST_CASE("STQ coordinates divide by Q and scale by the texture size") {
    Rig rig;
    rig.put_texel(Psm::Ct32, 2, 0, green);
    rig.set_texture(Psm::Ct32, 2, 2, tfx_decal);

    constexpr u32 two = 0x40000000;

    rig.set(Gs::reg_prim, prim_point | attr_texture);
    rig.set(Gs::reg_st, u64{0x3F800000}); // S=1, T=0
    rig.color(0x80000000, two);           // Q=2, so S/Q is one half
    rig.vertex(0, 0);

    CHECK((rig.pixel(0, 0) & 0x00FFFFFF) == (green & 0x00FFFFFF));
}

TEST_CASE("wrap modes follow CLAMP") {
    Rig rig;
    rig.put_texel(Psm::Ct32, 0, 0, red);
    rig.put_texel(Psm::Ct32, 1, 0, green);
    rig.put_texel(Psm::Ct32, 3, 0, blue);
    rig.set_texture(Psm::Ct32, 2, 2, tfx_decal | tcc_rgba);

    const auto point_at = [&](u32 u) {
        rig.set(Gs::reg_prim, prim_point | attr_texture | attr_uv);
        rig.texel_position(u, 0);
        rig.vertex(0, 0);
        return rig.pixel(0, 0);
    };

    SECTION("repeat") {
        rig.set(Gs::reg_clamp_1, 0);
        CHECK(point_at(5) == green);
    }
    SECTION("clamp") {
        rig.set(Gs::reg_clamp_1, 1);
        CHECK(point_at(9) == blue);
    }
    SECTION("region clamp") {
        rig.set(Gs::reg_clamp_1, 2 | (u64{1} << 4) | (u64{1} << 14));
        CHECK(point_at(9) == green);
        CHECK(point_at(0) == green);
    }
    SECTION("region repeat") {
        rig.set(Gs::reg_clamp_1, 3 | (u64{0} << 4) | (u64{1} << 14));
        CHECK(point_at(0) == green);
    }
}

TEST_CASE("bilinear filtering mixes neighbouring texels") {
    Rig rig;
    rig.put_texel(Psm::Ct32, 0, 0, 0x80000000);
    rig.put_texel(Psm::Ct32, 1, 0, 0x800000FF);
    rig.put_texel(Psm::Ct32, 0, 1, 0x80000000);
    rig.put_texel(Psm::Ct32, 1, 1, 0x800000FF);
    rig.set_texture(Psm::Ct32, 2, 2, tfx_decal);
    rig.set(Gs::reg_tex1_1, 1u << 5);
    rig.set(Gs::reg_clamp_1, 1 | (1u << 2));

    rig.set(Gs::reg_prim, prim_point | attr_texture | attr_uv);
    rig.set(Gs::reg_uv, u64{16} | (u64{8} << 16)); // Between the centres of texels 0 and 1
    rig.color(0x80000000);
    rig.vertex(0, 0);

    CHECK((rig.pixel(0, 0) & 0xFF) == 0x7F);
}

TEST_CASE("24-bit textures take alpha from TEXA") {
    Rig rig;
    rig.put_texel(Psm::Ct24, 0, 0, 0x102030);
    rig.put_texel(Psm::Ct24, 1, 0, 0);
    rig.set_texture(Psm::Ct24, 2, 2, tfx_decal | tcc_rgba);
    rig.set(Gs::reg_texa, 0x55);

    SECTION("TA0 by default") {
        textured_sprite(rig, 0, 0, 1, 1, 1);
        CHECK(rig.pixel(0, 0) == 0x55102030);
    }
    SECTION("AEM clears black") {
        rig.set(Gs::reg_texa, 0x55 | (1u << 15));
        rig.set(Gs::reg_prim, prim_point | attr_texture | attr_uv);
        rig.texel_position(1, 0);
        rig.vertex(0, 0);
        CHECK(rig.pixel(0, 0) >> 24 == 0);
    }
}

TEST_CASE("16-bit textures use their alpha bit to pick TA0 or TA1") {
    Rig rig;
    rig.put_texel(Psm::Ct16, 0, 0, 0x801F);
    rig.put_texel(Psm::Ct16, 1, 0, 0x001F);
    rig.set_texture(Psm::Ct16, 2, 2, tfx_decal | tcc_rgba);
    rig.set(Gs::reg_texa, 0x11 | (u64{0x22} << 32));

    textured_sprite(rig, 0, 0, 2, 1);

    CHECK(rig.pixel(0, 0) == 0x220000F8);
    CHECK(rig.pixel(1, 0) == 0x110000F8);
}

namespace {

// Writes a CLUT entry where CSM1 expects it, using the manual's swapped index bits.
void put_clut_entry_256(Rig& rig, u32 index, u32 color) {
    const u32 swapped = (index & 0xE7) | ((index & 0x08) << 1) | ((index & 0x10) >> 1);
    rig.gs.vram().write_pixel(Psm::Ct32, clut_base, 1, swapped & 0xF, swapped >> 4, color);
}

constexpr u64 clut_position = u64{clut_base} << 37;
constexpr u64 clut_load = u64{1} << 61;

} // namespace

TEST_CASE("8-bit textures read a 256-entry CLUT") {
    Rig rig;
    put_clut_entry_256(rig, 0x12, green);
    rig.put_texel(Psm::T8, 0, 0, 0x12);
    rig.set_texture(Psm::T8, 3, 3, tfx_decal | tcc_rgba | clut_position | clut_load);

    textured_sprite(rig, 0, 0, 1, 1, 1);

    CHECK(rig.pixel(0, 0) == green);
}

TEST_CASE("CSM1 swaps bits 3 and 4 of the index") {
    Rig rig;
    put_clut_entry_256(rig, 0x08, red);
    put_clut_entry_256(rig, 0x10, blue);
    rig.put_texel(Psm::T8, 0, 0, 0x08);
    rig.set_texture(Psm::T8, 3, 3, tfx_decal | tcc_rgba | clut_position | clut_load);

    textured_sprite(rig, 0, 0, 1, 1, 1);

    CHECK(rig.pixel(0, 0) == red);
}

TEST_CASE("4-bit textures read a 16-entry CLUT, with an offset") {
    Rig rig;
    rig.gs.vram().write_pixel(Psm::Ct32, clut_base, 1, 2, 1, green); // Entry 10
    rig.put_texel(Psm::T4, 0, 0, 10);

    SECTION("no offset") {
        rig.set_texture(Psm::T4, 3, 3, tfx_decal | tcc_rgba | clut_position | clut_load);
        textured_sprite(rig, 0, 0, 1, 1, 1);
        CHECK(rig.pixel(0, 0) == green);
    }
    SECTION("CSA moves the loaded entries") {
        rig.set_texture(Psm::T4, 3, 3,
                        tfx_decal | tcc_rgba | clut_position | clut_load | (u64{3} << 56));
        textured_sprite(rig, 0, 0, 1, 1, 1);
        CHECK(rig.pixel(0, 0) == green);
    }
}

TEST_CASE("16-bit CLUTs expand through TEXA") {
    Rig rig;
    rig.gs.vram().write_pixel(Psm::Ct16, clut_base, 1, 1, 0, 0x801F);
    rig.put_texel(Psm::T4, 0, 0, 1);
    rig.set(Gs::reg_texa, u64{0x33} << 32);
    rig.set_texture(Psm::T4, 3, 3,
                    tfx_decal | tcc_rgba | clut_position | clut_load | (u64{0x02} << 51));

    textured_sprite(rig, 0, 0, 1, 1, 1);

    CHECK(rig.pixel(0, 0) == 0x330000F8);
}

TEST_CASE("the CLUT only reloads when CLD says so") {
    Rig rig;
    rig.gs.vram().write_pixel(Psm::Ct32, clut_base, 1, 0, 0, red);
    rig.set_texture(Psm::T4, 3, 3, tfx_decal | tcc_rgba | clut_position | clut_load);

    rig.gs.vram().write_pixel(Psm::Ct32, clut_base, 1, 0, 0, green);

    SECTION("CLD 0 keeps the cached entry") {
        rig.set_texture(Psm::T4, 3, 3, tfx_decal | tcc_rgba | clut_position);
        textured_sprite(rig, 0, 0, 1, 1, 1);
        CHECK(rig.pixel(0, 0) == red);
    }
    SECTION("CLD 1 reloads") {
        rig.set_texture(Psm::T4, 3, 3, tfx_decal | tcc_rgba | clut_position | clut_load);
        textured_sprite(rig, 0, 0, 1, 1, 1);
        CHECK(rig.pixel(0, 0) == green);
    }
    SECTION("CLD 4 reloads only for a new base") {
        constexpr u64 compare_0 = u64{4} << 61;
        rig.set_texture(Psm::T4, 3, 3, tfx_decal | tcc_rgba | clut_position | compare_0);
        rig.gs.vram().write_pixel(Psm::Ct32, clut_base, 1, 0, 0, blue);
        rig.set_texture(Psm::T4, 3, 3, tfx_decal | tcc_rgba | clut_position | compare_0);
        textured_sprite(rig, 0, 0, 1, 1, 1);
        CHECK(rig.pixel(0, 0) == green);
    }
}

TEST_CASE("TEX2 replaces TEX0's format and CLUT fields") {
    Rig rig;
    rig.gs.vram().write_pixel(Psm::Ct32, clut_base, 1, 1, 0, green);
    rig.put_texel(Psm::T4, 0, 0, 1);
    rig.set_texture(Psm::Ct32, 3, 3, tfx_decal | tcc_rgba);

    rig.set(Gs::reg_tex2_1, (u64{static_cast<u8>(Psm::T4)} << 20) | clut_position | clut_load);
    textured_sprite(rig, 0, 0, 1, 1, 1);

    CHECK(rig.pixel(0, 0) == green);
}

TEST_CASE("a custom renderer sees each primitive") {
    class Counter final : public GsRenderer {
    public:
        explicit Counter(int& draws) : draws_{draws} {}

        void draw(const GsPrimitive& primitive, Vram&, const GsClut&) override {
            CHECK(primitive.type == GsPrimitiveType::Sprite);
            ++draws_;
        }

    private:
        int& draws_;
    };

    Rig rig;
    int draws = 0;
    rig.gs.set_renderer(std::make_unique<Counter>(draws));

    rig.draw_sprite(0, 0, 4, 4, red);

    // Reading VRAM waits for the drawing thread, so the count is only final after it.
    CHECK(rig.pixel(0, 0) == clear);
    CHECK(draws == 1);
}

namespace {

constexpr u64 fixed_lod = 1;

constexpr u64 tex1(u64 mmin, u64 max_level, s32 k_sixteenths, u64 flags = fixed_lod) {
    return flags | (max_level << 2) | (mmin << 6) |
           (u64{static_cast<u32>(k_sixteenths) & 0xFFF} << 32);
}

constexpr u32 level1_base = 0x1400;
constexpr u32 level2_base = 0x1800;

constexpr u32 level0_color = 0x80000040;
constexpr u32 level1_color = 0x80000080;
constexpr u32 level2_color = 0x800000C0;

// Fills three mip levels of a 4x4 texture with one colour each.
void set_up_mips(Rig& rig) {
    Vram& vram = rig.gs.vram();

    for (u32 y = 0; y < 4; ++y) {
        for (u32 x = 0; x < 4; ++x) {
            vram.write_pixel(Psm::Ct32, texture_base, 1, x, y, level0_color);
            vram.write_pixel(Psm::Ct32, level1_base, 1, x, y, level1_color);
            vram.write_pixel(Psm::Ct32, level2_base, 1, x, y, level2_color);
        }
    }

    rig.set(Gs::reg_miptbp1_1,
            u64{level1_base} | (u64{1} << 14) | (u64{level2_base} << 20) | (u64{1} << 34));
    rig.set_texture(Psm::Ct32, 2, 2, tfx_decal | tcc_rgba);
}

u32 draw_mip_point(Rig& rig) {
    rig.set(Gs::reg_prim, prim_point | attr_texture | attr_uv);
    rig.texel_position(0, 0);
    rig.vertex(0, 0);
    return rig.pixel(0, 0);
}

} // namespace

TEST_CASE("LOD at or below zero uses level 0") {
    Rig rig;
    set_up_mips(rig);
    rig.set(Gs::reg_tex1_1, tex1(2, 2, 0));

    CHECK(draw_mip_point(rig) == level0_color);
}

TEST_CASE("a fixed LOD selects a level") {
    Rig rig;
    set_up_mips(rig);

    rig.set(Gs::reg_tex1_1, tex1(2, 2, 1 * 16));
    CHECK(draw_mip_point(rig) == level1_color);

    rig.set(Gs::reg_tex1_1, tex1(2, 2, 2 * 16));
    CHECK(draw_mip_point(rig) == level2_color);
}

TEST_CASE("selection rounds to the nearest level") {
    Rig rig;
    set_up_mips(rig);

    rig.set(Gs::reg_tex1_1, tex1(2, 2, 16 + 7));
    CHECK(draw_mip_point(rig) == level1_color);

    rig.set(Gs::reg_tex1_1, tex1(2, 2, 16 + 9));
    CHECK(draw_mip_point(rig) == level2_color);
}

TEST_CASE("MXL limits the level") {
    Rig rig;
    set_up_mips(rig);

    rig.set(Gs::reg_tex1_1, tex1(2, 1, 6 * 16));

    CHECK(draw_mip_point(rig) == level1_color);
}

TEST_CASE("MMIN 0 and 1 stay on level 0") {
    Rig rig;
    set_up_mips(rig);

    rig.set(Gs::reg_tex1_1, tex1(0, 2, 2 * 16));

    CHECK(draw_mip_point(rig) == level0_color);
}

TEST_CASE("linear mip modes blend between levels") {
    Rig rig;
    set_up_mips(rig);

    rig.set(Gs::reg_tex1_1, tex1(3, 2, 16 + 8));

    CHECK((draw_mip_point(rig) & 0xFF) == ((0x80 + 0xC0) / 2));
}

TEST_CASE("Q selects a level through the LOD formula") {
    Rig rig;
    set_up_mips(rig);
    rig.set(Gs::reg_tex1_1, tex1(2, 2, 0, 0));

    rig.color(0x80000000, 0x3F000000); // Q = 0.5, so log2(1/Q) = 1
    CHECK(draw_mip_point(rig) == level1_color);

    rig.color(0x80000000, 0x3E800000); // Q = 0.25, so log2(1/Q) = 2
    CHECK(draw_mip_point(rig) == level2_color);
}

TEST_CASE("L scales the LOD") {
    Rig rig;
    set_up_mips(rig);
    rig.set(Gs::reg_tex1_1, tex1(2, 2, 0, u64{1} << 19));

    rig.color(0x80000000, 0x3F000000); // log2(1/Q) = 1, doubled by L

    CHECK(draw_mip_point(rig) == level2_color);
}

TEST_CASE("mip levels halve texture coordinates") {
    Rig rig;
    rig.gs.vram().write_pixel(Psm::Ct32, level1_base, 1, 1, 0, green);
    rig.set(Gs::reg_miptbp1_1, u64{level1_base} | (u64{1} << 14));
    rig.set_texture(Psm::Ct32, 2, 2, tfx_decal | tcc_rgba);
    rig.set(Gs::reg_tex1_1, tex1(2, 1, 1 * 16));

    rig.set(Gs::reg_prim, prim_point | attr_texture | attr_uv);
    rig.texel_position(2, 0);
    rig.vertex(0, 0);

    CHECK(rig.pixel(0, 0) == green);
}

TEST_CASE("levels 4 to 6 come from MIPTBP2") {
    Rig rig;
    rig.gs.vram().write_pixel(Psm::Ct32, level2_base, 1, 0, 0, green);
    rig.set(Gs::reg_miptbp2_1, u64{level2_base} | (u64{1} << 14));
    rig.set_texture(Psm::Ct32, 6, 6, tfx_decal | tcc_rgba);
    rig.set(Gs::reg_tex1_1, tex1(2, 4, 4 * 16));

    CHECK(draw_mip_point(rig) == green);
}

TEST_CASE("MTBA lays levels 1 to 3 out after the texture") {
    Rig rig;
    rig.set(Gs::reg_tex1_1, u64{1} << 9);

    rig.set_texture(Psm::Ct32, 5, 5); // 32x32 at 32 bits is 16 blocks

    rig.set(Gs::reg_prim, prim_sprite);

    class Capture final : public GsRenderer {
    public:
        explicit Capture(u64& result) : result_{result} {}

        void draw(const GsPrimitive& primitive, Vram&, const GsClut&) override {
            result_ = primitive.miptbp1;
        }

    private:
        u64& result_;
    };

    u64 mips = 0;
    rig.gs.set_renderer(std::make_unique<Capture>(mips));
    rig.vertex(0, 0);
    rig.vertex(1, 1);
    rig.gs.vram(); // Waits for the drawing thread.

    CHECK((mips & 0x3FFF) == texture_base + 16);
    CHECK(((mips >> 14) & 0x3F) == 1);
    CHECK(((mips >> 20) & 0x3FFF) == texture_base + 16 + 4);
    CHECK(((mips >> 40) & 0x3FFF) == texture_base + 16 + 4 + 1);
}

TEST_CASE("with the depth test off, every pixel passes and none writes Z") {
    Rig rig;
    rig.set(Gs::reg_zbuf_1, u64{z_page});
    rig.set(Gs::reg_test_1, 0); // ZTE 0, ZTST NEVER

    rig.draw_sprite(0, 0, 1, 1, red, 5);

    CHECK(rig.pixel(0, 0) == red);
    CHECK(rig.stored_z(0, 0) == 0);
}
