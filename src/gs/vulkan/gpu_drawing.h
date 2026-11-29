#pragma once

#include "gs/gs_drawing.h"
#include "gs/software_renderer.h"
#include "gs/vulkan/gpu_primitive.h"
#include "gs/vulkan/gpu_vram.h"
#include "gs/vulkan/vulkan_context.h"

#include <atomic>
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>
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
        // Where in the run of jobs it came with the preparing thread left the draw as the GPU
        // takes it, or none for one the CPU draws. Kept beside the jobs, not in them, so that a
        // job stays small for the GS's thread to hand over.
        u32 prepared = not_prepared;
        static constexpr u32 not_prepared = ~u32{0};
    };

    void enqueue(Job job);
    void run(const std::stop_token& stop);
    // The preparing thread: everything the GS submits passes through it in order, and it makes
    // each draw ready for the shader, which is most of what drawing costs the CPU, so that the
    // drawing thread is left the batches and the GPU. Nothing waits on it but that thread.
    void prepare(const std::stop_token& stop);

    // On the drawing thread.
    void draw(const GsPrimitive& primitive, const std::shared_ptr<const GsClut>& clut,
              const GpuPrimitive* prepared);
    void upload(const GsUpload& upload);
    void load_clut(const GsClutLoad& load);
    void bring_everything_back();
    void flush();
    void make_gpu_current();
    void bring_back(const VramPages& pages);
    // Runs a task now, or, if it needs pages the GPU has drawn or one before it is waiting,
    // sets it aside with a copy of its pages as they are now, and returns false.
    bool run_task(const Job& job);
    std::size_t snapshot(const VramPages& pages);
    // Runs the tasks set aside whose pages have come back, in turn, or all of them, waiting.
    // Returns how many ran.
    std::size_t run_set_aside(bool wait);
    bool needs_cpu(const GsPrimitive& primitive);
    // The batch's place for a CLUT, adding it if it isn't there yet.
    u32 batch_clut(const std::shared_ptr<const GsClut>& clut);
    u32 free_clut_slot();
    // Copies the CLUTs loaded on the GPU back to the CPU's, once every drawn page is back too.
    void bring_cluts_back();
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
    std::vector<u32> clut_slots_; // For each of cluts_, its slot in the GPU's pool, or no_slot

    // CLUTs loaded on the GPU from pages it drew, by the CPU's CLUT they'll fill in, with their
    // slots in the pool. The CPU's holds nothing until bring_cluts_back().
    struct OnGpu {
        std::shared_ptr<GsClut> clut;
        u32 slot;
    };
    std::unordered_map<const GsClut*, OnGpu> on_gpu_cluts_;
    std::vector<u32> free_clut_slots_;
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
    std::vector<GpuPrimitive> queue_prepared_; // What queue_'s draws index, under mutex_ too
    // What the GS's thread and the preparing thread share has lines of the cache to itself, away
    // from what the drawing thread writes.
    alignas(64) std::mutex prepare_mutex_;
    std::condition_variable_any prepare_ready_;
    std::vector<Job> to_prepare_;
    std::atomic<std::size_t> waiting_to_prepare_{0}; // to_prepare_'s size, to look at unlocked
    bool preparer_busy_ = false;    // It has jobs it hasn't passed on yet; under prepare_mutex_
    bool preparer_asleep_ = false;  // Under prepare_mutex_
    std::atomic<s64> preparing_{0}; // Nanoseconds the preparing thread has worked
    alignas(64) std::size_t submitted_ = 0;              // Only the GS's thread uses this.
    alignas(64) std::atomic<std::size_t> completed_ = 0; // Changed under mutex_; the GS's looks

    // Tasks set aside until the pages they read come back from the GPU, so that this thread goes
    // on drawing meanwhile, and the copies they read. A copy holds the pages that were on the
    // GPU, read back after the draws before the task, and the rest as the CPU had them then.
    struct Copy {
        Vram vram;
        VramPages pages;
        std::size_t read = 0; // The GPU's read back, while `reading`
        bool reading = false;
        u32 users = 0; // Tasks set aside that read it
    };
    struct SetAside {
        std::shared_ptr<const Task> task;
        std::size_t copy; // Or no_copy, for a task that reads nothing
    };
    static constexpr std::size_t no_copy = ~std::size_t{0};
    std::array<Copy, GpuVram::reads_in_flight> copies_;
    std::deque<SetAside> set_aside_;
    std::size_t latest_copy_ = no_copy;
    VramPages written_since_copy_; // Pages drawn or written since the latest copy was taken

    std::atomic<std::chrono::nanoseconds::rep> drawing_{0};
    std::chrono::nanoseconds waiting_{}; // Only the GS's thread uses this.

    std::jthread thread_; // Declared last, so that they stop before anything they use goes away
    std::jthread preparer_;
};
