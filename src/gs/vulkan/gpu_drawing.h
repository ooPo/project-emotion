#pragma once

#include "gs/gs_drawing.h"
#include "gs/software_renderer.h"
#include "gs/vulkan/gpu_primitive.h"
#include "gs/vulkan/gpu_vram.h"
#include "gs/vulkan/vulkan_context.h"

#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

// The GS's drawing on the GPU, from a thread of its own, as the CPU's drawing threads work: the GS
// queues draws, uploads and CLUT loads, and this thread sets them up and records them for the GPU,
// which is the only thread that talks to Vulkan.
//
// Draws collect into batches, which a batch's hazards cut short as the drawing threads' segments
// are: a primitive that reads a texture drawn earlier in the batch, or draws to other buffers over
// pages already drawn, starts a new one. Each batch starts running on the GPU as soon as it's
// recorded, without waiting, so the GPU works while the machine runs on.
//
// The GS's own VRAM, on the CPU, holds everything except the pages the GPU has drawn since they
// last came back. Uploads land in both, so a CLUT load waits for the GPU only when it reads a page
// the GPU drew. finish() brings back the drawn pages. From then until the GPU next does
// something, the GS may write its VRAM directly, so before then, any page that differs from a
// copy of what the GPU holds goes to the GPU.
//
// A primitive that samples its own targets reads them as they were before it began, from a copy
// the GPU makes. One whose frame and Z buffer alias has pixels that depend on each other in
// order, which the GPU's don't, so it's drawn on the CPU.
class GpuDrawing final : public GsDrawing {
public:
    GpuDrawing(std::unique_ptr<VulkanContext> context, Vram& vram);
    ~GpuDrawing() override;

    GpuDrawing(const GpuDrawing&) = delete;
    GpuDrawing& operator=(const GpuDrawing&) = delete;

    void submit(const GsPrimitive& primitive, std::shared_ptr<const GsClut> clut) override;
    void submit(std::shared_ptr<const GsUpload> upload) override;
    void submit(std::shared_ptr<const GsClutLoad> load) override;
    void submit(Task task, const VramPages& pages) override;
    void finish() override;
    void settle() override;
    // Idle, the GS may write its VRAM directly, so the GPU's must be checked against it after.
    bool idle() const override;
    HostTime host_time() const override;

private:
    struct Job {
        enum class Kind : u8 { draw, upload, clut_load, finish, task };
        Kind kind;
        GsPrimitive primitive;
        std::shared_ptr<const GsClut> clut;
        std::shared_ptr<const GsUpload> upload;
        std::shared_ptr<const GsClutLoad> clut_load;
        std::shared_ptr<const Task> task{};
        VramPages pages{};
    };

    void enqueue(Job job);
    void run(const std::stop_token& stop);

    // On the drawing thread.
    void draw(const GsPrimitive& primitive, const std::shared_ptr<const GsClut>& clut);
    void upload(const GsUpload& upload);
    void load_clut(const GsClutLoad& load);
    void bring_everything_back();
    void flush();
    void make_gpu_current();
    void bring_back(const VramPages& pages);
    bool needs_cpu(const GsPrimitive& primitive);
    const VramPages& targets_of(const GsPrimitive& primitive);
    const VramPages& reads_of(const GsPrimitive& primitive);

    std::unique_ptr<VulkanContext> context_;
    GpuVram gpu_;
    Vram& vram_;
    SoftwareRenderer software_;

    Vram gpu_copy_;   // What the GPU holds, except in the drawn pages
    VramPages drawn_; // Pages the GPU has drawn that the CPU's VRAM doesn't hold
    std::atomic<bool> nothing_drawn_{true};
    // The GS may have written its VRAM since the GPU last saw it.
    mutable std::atomic<bool> cpu_owns_{true};

    std::vector<GsPrimitive> batch_primitives_;
    std::vector<GpuPrimitive> batch_;
    std::vector<std::shared_ptr<const GsClut>> clut_pointers_;
    std::vector<GsClut> cluts_;
    VramPages drawn_pages_;
    VramPages read_pages_;

    // The last primitive's buffers and texture, and their pages, which the next usually shares.
    u64 targets_key_[3] = {~0ull, ~0ull, ~0ull};
    VramPages targets_;
    u64 reads_key_[5] = {~0ull, ~0ull, ~0ull, ~0ull, ~0ull};
    VramPages reads_;

    // The queue, between the GS's thread and this one.
    mutable std::mutex mutex_;
    std::condition_variable_any work_ready_;
    std::condition_variable done_;
    std::vector<Job> queue_;
    std::size_t submitted_ = 0; // Only the GS's thread uses this.
    std::size_t completed_ = 0;

    std::atomic<std::chrono::nanoseconds::rep> drawing_{0};
    std::chrono::nanoseconds waiting_{}; // Only the GS's thread uses this.

    std::jthread thread_; // Declared last, so that it stops before anything it uses goes away
};
