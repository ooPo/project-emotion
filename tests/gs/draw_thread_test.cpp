#include "gs/display.h"
#include "gs/draw_thread.h"
#include "gs/gs_drawing.h"

#include <atomic>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <memory>
#include <thread>

namespace {

// Draws nothing until it's let go, so the drawing side falls behind whatever sends to it.
class HeldRenderer : public GsRenderer {
public:
    std::atomic<bool> let_go{false};

    void draw(const GsPrimitive&, Vram&, const GsClut&) override {
        while (!let_go.load()) {
            std::this_thread::yield();
        }
    }
};

} // namespace

TEST_CASE("sending to the drawing threads waits while too much is in flight") {
    HeldRenderer renderer;
    Vram vram;
    GsDrawThread drawing{renderer, vram};
    const auto clut = std::make_shared<const GsClut>();
    const GsPrimitive primitive{};

    std::atomic<std::size_t> sent{0};
    std::thread sender{[&] {
        for (std::size_t i = 0; i < most_in_flight + 100; ++i) {
            drawing.submit(primitive, clut);
            ++sent;
        }
    }};

    // With nothing drawn, the sender gets as far as the limit, and no further.
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{10};
    while (sent.load() < most_in_flight && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds{1});
    }
    std::this_thread::sleep_for(std::chrono::milliseconds{200});
    CHECK(sent.load() == most_in_flight);

    // Drawing again, it sends the rest.
    renderer.let_go = true;
    sender.join();
    drawing.finish();
    CHECK(sent.load() == most_in_flight + 100);
}

namespace {

// Holds band 1 at the primitive that reads a texture until band 0 has drawn the one that writes
// over it, or a while has passed: in one segment, band 0 gets there first.
class RacingRenderer : public GsRenderer {
public:
    std::atomic<bool> written{false};
    bool read_after_write = false;

    void draw(const GsPrimitive&, Vram&, const GsClut&) override {}
    bool draws_in_bands() const override { return true; }
    void draw_band(const GsPrimitive& primitive, Vram&, const GsClut&, GsBand band) override {
        if (primitive.textured && band.index == 1) {
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds{300};
            while (!written.load() && std::chrono::steady_clock::now() < deadline) {
                std::this_thread::yield();
            }
            read_after_write = written.load();
        } else if (!primitive.textured && band.index == 0) {
            written = true;
        }
    }
};

GsPrimitive triangle(u64 frame_page) {
    GsPrimitive primitive{};
    primitive.type = GsPrimitiveType::Triangle;
    primitive.frame = frame_page | (u64{1} << 16); // One 64-pixel column, 32 bits a pixel
    primitive.zbuf = u64{1} << 32;                 // Z isn't written
    primitive.scissor = (u64{63} << 48) | (u64{63} << 16);
    return primitive;
}

} // namespace

TEST_CASE("a primitive that draws over a texture an earlier one reads waits for every band") {
    // The first reads a 64 by 64 texture at the start of VRAM and draws far away; the second
    // draws over that texture.
    GsPrimitive reader = triangle(100);
    reader.textured = true;
    reader.tex0 = (u64{1} << 14) | (u64{6} << 26) | (u64{6} << 30);
    const GsPrimitive writer = triangle(0);
    REQUIRE(texture_reads(reader).overlaps(drawn_frame_pages(writer)));
    REQUIRE_FALSE(drawn_frame_pages(reader).overlaps(drawn_frame_pages(writer)));
    REQUIRE_FALSE(samples_own_targets(reader));

    RacingRenderer renderer;
    Vram vram;
    GsDrawThread drawing{renderer, vram, 2};
    const auto clut = std::make_shared<const GsClut>();
    drawing.submit(reader, clut);
    drawing.submit(writer, clut);
    drawing.finish();

    CHECK_FALSE(renderer.read_after_write);
}
