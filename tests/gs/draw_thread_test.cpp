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
