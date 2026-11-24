#include "gs/display.h"

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <memory>

namespace {

constexpr u32 pmode = 0x0;
constexpr u32 smode2 = 0x2;
constexpr u32 dispfb1 = 0x7;
constexpr u32 display1 = 0x8;
constexpr u32 dispfb2 = 0x9;
constexpr u32 display2 = 0xA;
constexpr u32 bgcolor = 0xE;

constexpr u64 enable_1 = 1;
constexpr u64 enable_2 = 2;
constexpr u64 fixed_alpha = 1u << 5;
constexpr u64 over_background = 1u << 7;

constexpr u64 dispfb(u32 page, u32 width_units, Psm psm = Psm::Ct32, u32 x = 0, u32 y = 0) {
    return u64{page} | (u64{width_units} << 9) | (u64{static_cast<u8>(psm)} << 15) |
           (u64{x} << 32) | (u64{y} << 43);
}

constexpr u64 display(u32 width, u32 height, u32 scale_x = 1, u32 scale_y = 1, u32 dx = 0,
                      u32 dy = 0) {
    return u64{dx} | (u64{dy} << 12) | (u64{scale_x - 1} << 23) | (u64{scale_y - 1} << 27) |
           (u64{width * scale_x - 1} << 32) | (u64{height * scale_y - 1} << 44);
}

constexpr u32 opaque(u32 rgb) {
    return rgb | 0xFF000000;
}

struct Rig {
    GsPrivilegedRegisters registers{};
    std::unique_ptr<Vram> vram = std::make_unique<Vram>();

    void put(u32 page, u32 x, u32 y, u32 value) {
        vram->write_pixel(Psm::Ct32, page * 32, 1, x, y, value);
    }

    GsFrame frame() { return compose_frame(registers, *vram); }
};

} // namespace

TEST_CASE("no enabled circuit gives no frame") {
    Rig rig;

    const GsFrame frame = rig.frame();

    CHECK(frame.width == 0);
    CHECK(frame.pixels.empty());
}

TEST_CASE("one circuit shows its rectangle") {
    Rig rig;
    rig.put(0, 0, 0, 0x80112233);
    rig.put(0, 3, 1, 0x80445566);
    rig.registers[pmode] = enable_1 | fixed_alpha | (u64{255} << 8);
    rig.registers[dispfb1] = dispfb(0, 1);
    rig.registers[display1] = display(4, 2);

    const GsFrame frame = rig.frame();

    REQUIRE(frame.width == 4);
    REQUIRE(frame.height == 2);
    CHECK(frame.pixels[0] == opaque(0x112233));
    CHECK(frame.pixels[7] == opaque(0x445566));
}

TEST_CASE("interlaced FRAME mode shows each buffer line twice") {
    Rig rig;
    rig.put(0, 0, 0, 0x80112233);
    rig.put(0, 0, 1, 0x80445566);
    rig.registers[pmode] = enable_1 | fixed_alpha | (u64{255} << 8);
    rig.registers[smode2] = 0b11;
    rig.registers[dispfb1] = dispfb(0, 1);
    rig.registers[display1] = display(1, 4);

    const GsFrame frame = rig.frame();

    REQUIRE(frame.height == 4);
    CHECK(frame.pixels[0] == opaque(0x112233));
    CHECK(frame.pixels[1] == opaque(0x112233));
    CHECK(frame.pixels[2] == opaque(0x445566));
    CHECK(frame.pixels[3] == opaque(0x445566));
}

TEST_CASE("interlaced FIELD mode reads every line of the woven picture") {
    Rig rig;
    rig.put(0, 0, 1, 0x80445566);
    rig.registers[pmode] = enable_1 | fixed_alpha | (u64{255} << 8);
    rig.registers[smode2] = 0b01;
    rig.registers[dispfb1] = dispfb(0, 1);
    rig.registers[display1] = display(1, 2);

    CHECK(rig.frame().pixels[1] == opaque(0x445566));
}

TEST_CASE("magnification divides back to buffer pixels") {
    Rig rig;
    rig.registers[pmode] = enable_1;
    rig.registers[dispfb1] = dispfb(0, 1);
    rig.registers[display1] = display(32, 16, 4, 2);

    const GsFrame frame = rig.frame();

    CHECK(frame.width == 32);
    CHECK(frame.height == 16);
}

TEST_CASE("the buffer offset selects a different part of memory") {
    Rig rig;
    rig.put(0, 5, 6, 0x80ABCDEF);
    rig.registers[pmode] = enable_1 | fixed_alpha | (u64{255} << 8);
    rig.registers[dispfb1] = dispfb(0, 1, Psm::Ct32, 5, 6);
    rig.registers[display1] = display(2, 2);

    CHECK(rig.frame().pixels[0] == opaque(0xABCDEF));
}

TEST_CASE("16-bit buffers expand") {
    Rig rig;
    rig.vram->write_pixel(Psm::Ct16, 0, 1, 0, 0, 0x001F);
    rig.registers[pmode] = enable_1 | fixed_alpha | (u64{255} << 8);
    rig.registers[dispfb1] = dispfb(0, 1, Psm::Ct16);
    rig.registers[display1] = display(2, 2);

    CHECK(rig.frame().pixels[0] == opaque(0xF8));
}

TEST_CASE("the fixed alpha blends circuit 1 over circuit 2") {
    Rig rig;
    rig.put(0, 0, 0, 0x800000FF);
    rig.put(1, 0, 0, 0x80000000);
    rig.registers[pmode] = enable_1 | enable_2 | fixed_alpha | (u64{0x80} << 8);
    rig.registers[dispfb1] = dispfb(0, 1);
    rig.registers[display1] = display(2, 2);
    rig.registers[dispfb2] = dispfb(1, 1);
    rig.registers[display2] = display(2, 2);

    CHECK(rig.frame().pixels[0] == opaque(0x80));
}

TEST_CASE("pixel alpha treats 0x80 as opaque") {
    Rig rig;
    rig.put(0, 0, 0, 0x800000FF);
    rig.put(1, 0, 0, 0x80000022);
    rig.registers[pmode] = enable_1 | enable_2;
    rig.registers[dispfb1] = dispfb(0, 1);
    rig.registers[display1] = display(2, 2);
    rig.registers[dispfb2] = dispfb(1, 1);
    rig.registers[display2] = display(2, 2);

    CHECK(rig.frame().pixels[0] == opaque(0xFF));
}

TEST_CASE("SLBG blends with the background colour instead") {
    Rig rig;
    rig.put(0, 0, 0, 0x00000000);
    rig.put(1, 0, 0, 0x800000FF);
    rig.registers[pmode] = enable_1 | enable_2 | over_background;
    rig.registers[dispfb1] = dispfb(0, 1);
    rig.registers[display1] = display(2, 2);
    rig.registers[dispfb2] = dispfb(1, 1);
    rig.registers[display2] = display(2, 2);
    rig.registers[bgcolor] = 0x00AA00;

    CHECK(rig.frame().pixels[0] == opaque(0x00AA00));
}

TEST_CASE("circuit 2 alone shows through") {
    Rig rig;
    rig.put(1, 0, 0, 0x80123456);
    rig.registers[pmode] = enable_2;
    rig.registers[dispfb2] = dispfb(1, 1);
    rig.registers[display2] = display(4, 2);

    CHECK(rig.frame().pixels[0] == opaque(0x123456));
}

TEST_CASE("circuits can sit at different positions") {
    Rig rig;
    rig.put(0, 0, 0, 0x800000FF);
    rig.put(1, 0, 0, 0x8000FF00);
    rig.registers[pmode] = enable_1 | enable_2 | fixed_alpha | (u64{255} << 8);
    rig.registers[dispfb1] = dispfb(0, 1);
    rig.registers[display1] = display(2, 2, 1, 1, 100, 50);
    rig.registers[dispfb2] = dispfb(1, 1);
    rig.registers[display2] = display(2, 2, 1, 1, 102, 50);

    const GsFrame frame = rig.frame();

    REQUIRE(frame.width == 4);
    REQUIRE(frame.height == 2);
    CHECK(frame.pixels[0] == opaque(0xFF));
    CHECK(frame.pixels[2] == opaque(0xFF00));
}

TEST_CASE("a frame hash changes with any pixel") {
    GsFrame a{.width = 2, .height = 1, .pixels = {1, 2}};
    GsFrame b = a;

    CHECK(hash_frame(a) == hash_frame(b));

    b.pixels[1] = 3;
    CHECK(hash_frame(a) != hash_frame(b));
}

TEST_CASE("a frame hash includes its shape") {
    const GsFrame wide{.width = 2, .height = 1, .pixels = {1, 2}};
    const GsFrame tall{.width = 1, .height = 2, .pixels = {1, 2}};

    CHECK(hash_frame(wide) != hash_frame(tall));
}

namespace {

constexpr u32 smode1 = 0x1;
constexpr u32 syncv = 0x6;

// What the kernel programs for each video mode.
constexpr u64 ntsc_smode1 = 0x740814504;
constexpr u64 ntsc_syncv = 0x00C7800601A01801;
constexpr u64 hd1080_smode1 = 0x3402204B2;
constexpr u64 hd1080_syncv = 0x0150E00201C00005;
constexpr u64 hd720_smode1 = 0x13402204B2;
constexpr u64 hd720_syncv = 0x00AB400001400005;

GsVideoTiming timing_for(u64 mode, u64 sync, u64 interlaced) {
    GsPrivilegedRegisters registers{};
    registers[smode1] = mode;
    registers[smode2] = interlaced;
    registers[syncv] = sync;
    return video_timing(registers);
}

} // namespace

TEST_CASE("unprogrammed sync registers mean NTSC") {
    const GsVideoTiming timing = video_timing(GsPrivilegedRegisters{});

    CHECK(timing.lines_in_even_field == 262);
    CHECK(timing.lines_in_odd_field == 263);
    CHECK(timing.display_lines == 240);
    CHECK(timing.ticks_per_line == ntsc_ticks_per_line);
}

TEST_CASE("NTSC's sync registers describe a 525 line frame") {
    const GsVideoTiming timing = timing_for(ntsc_smode1, ntsc_syncv, 1);

    CHECK(timing.lines_in_even_field == 262);
    CHECK(timing.lines_in_odd_field == 263);
    CHECK(timing.display_lines == 240);
    CHECK(timing.ticks_per_line == ntsc_ticks_per_line);
}

TEST_CASE("standard definition keeps two fields when it isn't interlaced") {
    const GsVideoTiming timing = timing_for(ntsc_smode1, ntsc_syncv, 0);

    CHECK(timing.lines_in_even_field == 262);
    CHECK(timing.ticks_per_line == ntsc_ticks_per_line);
}

TEST_CASE("1080i splits 1125 lines across two fields") {
    const GsVideoTiming timing = timing_for(hd1080_smode1, hd1080_syncv, 1);

    CHECK(timing.lines_in_even_field == 562);
    CHECK(timing.lines_in_odd_field == 563);
    CHECK(timing.display_lines == 540);
    CHECK(timing.ticks_per_line < ntsc_ticks_per_line / 2);
}

TEST_CASE("720p scans all 750 lines in one field") {
    const GsVideoTiming timing = timing_for(hd720_smode1, hd720_syncv, 0);

    CHECK(timing.lines_in_even_field == 750);
    CHECK(timing.lines_in_odd_field == 750);
    CHECK(timing.display_lines == 720);
    CHECK(timing.ticks_per_line == 525 * ntsc_ticks_per_line / 2 / 750);
}

TEST_CASE("composing line by line matches composing a whole frame") {
    Rig rig;
    rig.registers[pmode] = enable_1;
    rig.registers[dispfb1] = dispfb(0, 1);
    rig.registers[display1] = display(4, 4);
    for (u32 y = 0; y < 4; ++y) {
        for (u32 x = 0; x < 4; ++x) {
            rig.vram->write_pixel(Psm::Ct32, 0, 1, x, y, 0x80000000 + 0x10000 * y + x + 1);
        }
    }

    GsFrame frame = compose_frame(rig.registers, *rig.vram);
    std::ranges::fill(frame.pixels, 0u);

    for (u32 line = 0; line < 4; ++line) {
        compose_line(rig.registers, *rig.vram, {line, 4, false, false}, frame);
    }

    CHECK(frame.pixels == rig.frame().pixels);
}

TEST_CASE("a line shows VRAM as it was when the beam passed") {
    Rig rig;
    rig.registers[pmode] = enable_1;
    rig.registers[dispfb1] = dispfb(0, 1);
    rig.registers[display1] = display(1, 2);

    GsFrame frame = rig.frame();

    rig.vram->write_pixel(Psm::Ct32, 0, 1, 0, 0, 0x800000FF);
    compose_line(rig.registers, *rig.vram, {0, 2, false, false}, frame);
    rig.vram->write_pixel(Psm::Ct32, 0, 1, 0, 0, 0x8000FF00);
    rig.vram->write_pixel(Psm::Ct32, 0, 1, 0, 1, 0x8000FF00);
    compose_line(rig.registers, *rig.vram, {1, 2, false, false}, frame);

    CHECK((frame.pixels[0] & 0xFFFFFF) == 0x0000FF);
    CHECK((frame.pixels[1] & 0xFFFFFF) == 0x00FF00);
}

TEST_CASE("interlaced FIELD mode leaves the other field's rows alone") {
    Rig rig;
    rig.registers[pmode] = enable_1;
    rig.registers[smode2] = 0b01;
    rig.registers[dispfb1] = dispfb(0, 1);
    rig.registers[display1] = display(1, 2);

    GsFrame frame = rig.frame();

    rig.vram->write_pixel(Psm::Ct32, 0, 1, 0, 0, 0x800000FF);
    rig.vram->write_pixel(Psm::Ct32, 0, 1, 0, 1, 0x800000FF);
    compose_line(rig.registers, *rig.vram, {0, 1, true, true}, frame);

    CHECK((frame.pixels[0] & 0xFFFFFF) == 0);
    CHECK((frame.pixels[1] & 0xFFFFFF) == 0x0000FF);
}

TEST_CASE("the beam reaches a picture at DISPLAY's offset") {
    Rig rig;
    rig.registers[pmode] = enable_1;
    rig.registers[dispfb1] = dispfb(0, 1);
    rig.registers[display1] = display(1, 2, 1, 1, 0, 10);

    GsFrame frame = rig.frame();
    rig.vram->write_pixel(Psm::Ct32, 0, 1, 0, 0, 0x800000FF);

    compose_line(rig.registers, *rig.vram, {9, 20, false, false}, frame);
    CHECK((frame.pixels[0] & 0xFFFFFF) == 0);

    compose_line(rig.registers, *rig.vram, {10, 20, false, false}, frame);
    CHECK((frame.pixels[0] & 0xFFFFFF) == 0x0000FF);
}

TEST_CASE("a picture too low for the field is still shown whole") {
    Rig rig;
    rig.registers[pmode] = enable_1;
    rig.registers[dispfb1] = dispfb(0, 1);
    rig.registers[display1] = display(1, 2, 1, 1, 0, 19);

    GsFrame frame = rig.frame();
    rig.vram->write_pixel(Psm::Ct32, 0, 1, 0, 1, 0x800000FF);

    compose_line(rig.registers, *rig.vram, {19, 20, false, false}, frame);

    CHECK((frame.pixels[1] & 0xFFFFFF) == 0x0000FF);
}

TEST_CASE("a circuit that was enabled but never set up doesn't stretch the picture") {
    Vram vram;
    GsPrivilegedRegisters registers{};
    constexpr u32 dx = 125;
    constexpr u32 dy = 50;

    registers[pmode] = enable_1 | enable_2;
    registers[dispfb2] = dispfb(0, 1);
    registers[display2] = display(64, 32, 1, 1, dx, dy);

    const GsFrame frame = compose_frame(registers, vram);

    CHECK(frame.width == 64);
    CHECK(frame.height == 32);
}

TEST_CASE("a range of pages is every page from its first to before its end, wrapping") {
    for (u32 first = 0; first < VramPages::count; first += 7) {
        for (u32 end = first; end < first + VramPages::count + 9; end += 5) {
            const VramPages range = VramPages::range(first, end);
            for (u32 page = 0; page < VramPages::count; ++page) {
                const bool inside = end - first >= VramPages::count ||
                                    (page + VramPages::count - first) % VramPages::count <
                                        end - first;
                REQUIRE(range.pages.test(page) == inside);
            }
        }
    }
}

TEST_CASE("a mipmapped texture reads only its levels") {
    // A 256x256 32-bit texture at page 0, 256 pixels across, with level 1, 128x128, at page 100.
    GsPrimitive primitive{};
    primitive.textured = true;
    primitive.tex0 = u64{0} | (u64{4} << 14) | (u64{8} << 26) | (u64{8} << 30);
    primitive.tex1 = (u64{1} << 2) | (u64{2} << 6); // MXL 1, MMIN nearest-mipmap
    primitive.miptbp1 = u64{100 * 32} | (u64{2} << 14);
    const VramPages pages = texture_pages(primitive);
    CHECK(pages.pages.count() == 32 + 8);
    CHECK(pages.pages.test(0));
    CHECK(pages.pages.test(31));
    CHECK(!pages.pages.test(32));
    CHECK(pages.pages.test(100));
    CHECK(pages.pages.test(107));
    CHECK(!pages.pages.test(108));
}

TEST_CASE("the displayed pages are the rows the circuits read, not the lines they fill") {
    // Tekken Tag Tournament's display: 512 lines in interlaced FRAME mode, from 256 rows of a
    // 640-wide 32-bit buffer at page 140, with the next frame drawn just below it.
    GsPrivilegedRegisters registers{};
    registers[pmode] = enable_1 | enable_2;
    registers[smode2] = 0b11;
    registers[dispfb1] = registers[dispfb2] = dispfb(140, 10);
    registers[display1] = registers[display2] = display(640, 512);
    VramPages pages = displayed_pages(registers);
    CHECK(pages.pages.count() == 80);
    CHECK(pages.pages.test(140));
    CHECK(pages.pages.test(219));
    CHECK(!pages.pages.test(220));

    // Without interlacing, each line is a row of its own, and MAGV repeats rows.
    registers[smode2] = 0;
    registers[display1] = registers[display2] = display(640, 224, 1, 2);
    pages = displayed_pages(registers);
    CHECK(pages.pages.count() == 70);
    CHECK(!pages.pages.test(210));
}

TEST_CASE("a triangle with REGION_CLAMP on both axes reads only the region") {
    // As Tekken Tag Tournament's: an 8-bit texture at page 497, 128 wide and 1,024 tall, which
    // would wrap past the end of memory onto page 0, clamped to a region of its first rows.
    GsPrimitive primitive{};
    primitive.type = GsPrimitiveType::Triangle;
    primitive.textured = true;
    primitive.tex0 = u64{497 * 32} | (u64{2} << 14) | (u64{static_cast<u8>(Psm::T8)} << 20) |
                     (u64{7} << 26) | (u64{10} << 30);
    const auto region = [](u64 min_u, u64 max_u, u64 min_v, u64 max_v) {
        return u64{2} | (u64{2} << 2) | (min_u << 4) | (max_u << 14) | (min_v << 24) |
               (max_v << 34);
    };
    primitive.clamp = region(0, 127, 0, 63);
    VramPages pages = texture_reads(primitive);
    CHECK(pages.pages.count() == 1);
    CHECK(pages.pages.test(497));
    CHECK(!pages.pages.test(0));

    // Clamped any other way, it may read the whole texture.
    primitive.clamp = 0;
    pages = texture_reads(primitive);
    CHECK(pages.pages.test(0));
}
