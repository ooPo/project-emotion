#pragma once

#include "common/types.h"
#include "gs/gs_renderer.h"
#include "gs/vram.h"

#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

// Draws primitives on a host thread of its own, in the order they arrive. Nothing else may touch
// VRAM until finish() returns, so the GS calls it before every other use. Guest time never
// depends on when the thread runs, which keeps runs reproducible.
class GsDrawThread {
public:
    GsDrawThread(GsRenderer& renderer, Vram& vram);
    ~GsDrawThread();

    GsDrawThread(const GsDrawThread&) = delete;
    GsDrawThread& operator=(const GsDrawThread&) = delete;

    void submit(const GsPrimitive& primitive, std::shared_ptr<const GsClut> clut);

    // Swaps the renderer, which only works between draws, so finish() first.
    void use(GsRenderer& renderer) { renderer_ = &renderer; }

    // Waits for everything submitted, and returns how many pixels each primitive wrote, in order.
    std::vector<u64> finish();

    bool idle() const { return submitted_ == 0; }

private:
    struct Job {
        GsPrimitive primitive;
        std::shared_ptr<const GsClut> clut;
    };

    void run(const std::stop_token& stop);

    GsRenderer* renderer_;
    Vram& vram_;

    std::mutex mutex_;
    std::condition_variable_any work_ready_;
    std::condition_variable done_;
    std::vector<Job> queue_;
    std::vector<u64> pixels_;
    std::size_t submitted_ = 0; // Only the GS's thread uses this.
    std::size_t completed_ = 0;

    // Declared last, so that it stops before anything it uses goes away.
    std::jthread thread_;
};
