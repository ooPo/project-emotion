#pragma once

#include "common/types.h"
#include "gs/display.h"
#include "gs/gs_renderer.h"
#include "gs/vram.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <span>
#include <thread>
#include <vector>

// Draws primitives on host threads of its own, in the order they arrive. Nothing else may touch
// VRAM until finish() returns, so the GS calls it before every other use. Guest time never
// depends on when the threads run, which keeps runs reproducible.
//
// With more than one band, each thread draws every primitive's rows in its band, so a batch runs
// in segments: a primitive that could read what another band drew in the same segment, such as a
// texture drawn a moment ago, starts a new one, and the threads meet at each boundary.
class GsDrawThread {
public:
    GsDrawThread(GsRenderer& renderer, Vram& vram, u32 bands = 1);
    ~GsDrawThread();

    GsDrawThread(const GsDrawThread&) = delete;
    GsDrawThread& operator=(const GsDrawThread&) = delete;

    void submit(const GsPrimitive& primitive, std::shared_ptr<const GsClut> clut);

    // Swaps the renderer, which only works between draws, so finish() first.
    void use(GsRenderer& renderer) { renderer_ = &renderer; }

    // Waits for everything submitted, and returns how many pixels each primitive wrote, in order.
    std::vector<u64> finish();

    bool idle() const { return submitted_ == 0; }

    // Host time spent so far: drawing, summed over every thread, and waiting in finish().
    struct HostTime {
        std::chrono::nanoseconds drawing{};
        std::chrono::nanoseconds waiting{};
        u32 threads = 1;
    };
    HostTime host_time() const {
        return {std::chrono::nanoseconds{drawing_.load(std::memory_order_relaxed)}, waiting_,
                bands_};
    }

    // A sensible number of bands for this host, which PS2EMU_GS_THREADS can override.
    static u32 default_bands();

private:
    struct Job {
        GsPrimitive primitive;
        std::shared_ptr<const GsClut> clut;
    };

    void run(const std::stop_token& stop);
    void draw_batch(std::span<const Job> batch, std::vector<u64>& drawn);
    void draw_segment(std::span<const Job> segment, std::span<u64> drawn);
    void help(const std::stop_token& stop, u32 band);

    GsRenderer* renderer_;
    Vram& vram_;
    u32 bands_;

    std::mutex mutex_;
    std::condition_variable_any work_ready_;
    std::condition_variable done_;
    std::vector<Job> queue_;
    std::vector<u64> pixels_;
    std::size_t submitted_ = 0; // Only the GS's thread uses this.
    std::size_t completed_ = 0;

    // Adds the time since `started` to the drawing total.
    void count_drawing(std::chrono::steady_clock::time_point started) {
        drawing_.fetch_add((std::chrono::steady_clock::now() - started).count(),
                           std::memory_order_relaxed);
    }
    std::atomic<std::chrono::nanoseconds::rep> drawing_{0};
    std::chrono::nanoseconds waiting_{}; // Only the GS's thread uses this.

    // A segment that the helpers draw their bands of.
    std::mutex segment_mutex_;
    std::condition_variable_any segment_ready_;
    std::condition_variable segment_done_;
    std::span<const Job> segment_;
    std::vector<std::vector<u64>> band_pixels_;
    u64 segment_number_ = 0;
    u32 helpers_left_ = 0;

    // Declared last, so that they stop before anything they use goes away.
    std::vector<std::jthread> helpers_;
    std::jthread thread_;
};
