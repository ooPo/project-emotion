#include "gs/vulkan/gpu_drawing.h"

#include "common/bits.h"
#include "common/thread_name.h"

#include <algorithm>
#include <cstring>
#include <span>

namespace {

constexpr std::size_t most_in_a_batch = 2048;
constexpr std::size_t page_bytes = Vram::size / VramPages::count;

} // namespace

GpuDrawing::GpuDrawing(std::unique_ptr<VulkanContext> context, Vram& vram)
    : context_{std::move(context)}, gpu_{*context_}, vram_{vram} {
    thread_ = std::jthread{[this](const std::stop_token& stop) {
        name_this_thread("gpu");
        run(stop);
    }};
}

GpuDrawing::~GpuDrawing() {
    thread_.request_stop();
    work_ready_.notify_all();
    thread_.join();
}

// --- The GS's side ---

// Waits first while too much is in flight, as GsDrawing says.
void GpuDrawing::enqueue(Job job) {
    {
        std::unique_lock lock{mutex_};
        if (submitted_ - completed_ >= most_in_flight) {
            const auto started = std::chrono::steady_clock::now();
            done_.wait(lock, [this] { return submitted_ - completed_ < most_in_flight; });
            waiting_ += std::chrono::steady_clock::now() - started;
        }
        queue_.push_back(std::move(job));
    }
    ++submitted_;
    work_ready_.notify_one();
}

void GpuDrawing::submit(const GsPrimitive& primitive, std::shared_ptr<const GsClut> clut) {
    enqueue({Job::Kind::draw, primitive, std::move(clut), nullptr, nullptr});
}

void GpuDrawing::submit(std::shared_ptr<const GsUpload> upload) {
    enqueue({Job::Kind::upload, {}, nullptr, std::move(upload), nullptr});
}

void GpuDrawing::submit(std::shared_ptr<const GsClutLoad> load) {
    enqueue({Job::Kind::clut_load, {}, nullptr, nullptr, std::move(load)});
}

void GpuDrawing::submit(Task task, const VramPages& pages) {
    enqueue({Job::Kind::task, {}, nullptr, nullptr, nullptr,
             std::make_shared<const Task>(std::move(task)), pages});
}

void GpuDrawing::settle() {
    const auto started = std::chrono::steady_clock::now();
    std::unique_lock lock{mutex_};
    done_.wait(lock, [this] { return completed_ == submitted_; });
    submitted_ = 0;
    completed_ = 0;
    waiting_ += std::chrono::steady_clock::now() - started;
}

void GpuDrawing::finish() {
    const auto started = std::chrono::steady_clock::now();
    enqueue({Job::Kind::finish, {}, nullptr, nullptr, nullptr});
    std::unique_lock lock{mutex_};
    done_.wait(lock, [this] { return completed_ == submitted_; });
    submitted_ = 0;
    completed_ = 0;
    waiting_ += std::chrono::steady_clock::now() - started;
}

bool GpuDrawing::idle() const {
    bool idle = false;
    {
        const std::lock_guard lock{mutex_};
        idle = completed_ == submitted_ && nothing_drawn_.load(std::memory_order_acquire);
    }
    if (idle) {
        cpu_owns_.store(true, std::memory_order_release);
    }
    return idle;
}

GsDrawing::HostTime GpuDrawing::host_time() const {
    return {std::chrono::nanoseconds{drawing_.load(std::memory_order_relaxed)}, waiting_, 1};
}

// --- The drawing thread ---

// Takes everything waiting at once, so that a busy GS doesn't lock for every primitive.
void GpuDrawing::run(const std::stop_token& stop) {
    std::vector<Job> jobs;
    for (;;) {
        {
            std::unique_lock lock{mutex_};
            if (!work_ready_.wait(lock, stop, [this] { return !queue_.empty(); })) {
                return;
            }
            std::swap(jobs, queue_);
        }
        const auto started = std::chrono::steady_clock::now();
        for (const Job& job : jobs) {
            switch (job.kind) {
            case Job::Kind::draw: draw(job.primitive, job.clut); break;
            case Job::Kind::upload: upload(*job.upload); break;
            case Job::Kind::clut_load: load_clut(*job.clut_load); break;
            case Job::Kind::finish: bring_everything_back(); break;
            case Job::Kind::task:
                bring_back(job.pages);
                (*job.task)(vram_);
                break;
            }
        }
        drawing_.fetch_add((std::chrono::steady_clock::now() - started).count(),
                           std::memory_order_relaxed);
        {
            const std::lock_guard lock{mutex_};
            completed_ += jobs.size();
        }
        done_.notify_all();
        jobs.clear();
    }
}

const VramPages& GpuDrawing::targets_of(const GsPrimitive& primitive) {
    // A sprite's targets follow its vertices.
    if (primitive.type == GsPrimitiveType::Sprite) {
        std::fill(std::begin(targets_key_), std::end(targets_key_), ~0ull);
        targets_ = drawn_frame_pages(primitive);
        targets_.add(drawn_z_pages(primitive));
        return targets_;
    }
    const u64 key[3] = {primitive.frame, primitive.zbuf, primitive.scissor};
    if (!std::equal(key, key + 3, targets_key_)) {
        std::copy(key, key + 3, targets_key_);
        targets_ = primitive_frame_pages(primitive);
        targets_.add(primitive_z_pages(primitive));
    }
    return targets_;
}

const VramPages& GpuDrawing::reads_of(const GsPrimitive& primitive) {
    static const VramPages none{};
    if (!primitive.textured) {
        return none;
    }
    // A sprite's reads follow its vertices.
    if (primitive.type == GsPrimitiveType::Sprite) {
        std::fill(std::begin(reads_key_), std::end(reads_key_), ~0ull);
        reads_ = texture_reads(primitive);
        return reads_;
    }
    // Anything else's depend only on these.
    const u64 key[5] = {primitive.tex0, primitive.tex1, primitive.clamp, primitive.miptbp1,
                        primitive.miptbp2};
    if (!std::equal(key, key + 5, reads_key_)) {
        std::copy(key, key + 5, reads_key_);
        reads_ = texture_reads(primitive);
    }
    return reads_;
}

bool GpuDrawing::needs_cpu(const GsPrimitive& primitive) {
    return targets_alias(primitive);
}

// Sends the pages the GS changed while it held its VRAM.
void GpuDrawing::make_gpu_current() {
    if (!cpu_owns_.exchange(false, std::memory_order_acq_rel)) {
        return;
    }
    VramPages changed;
    for (u32 page = 0; page < VramPages::count; ++page) {
        const std::size_t at = page * page_bytes;
        if (std::memcmp(vram_.data() + at, gpu_copy_.data() + at, page_bytes) != 0) {
            changed.pages.set(page);
            std::memcpy(gpu_copy_.data() + at, vram_.data() + at, page_bytes);
        }
    }
    if (!changed.empty()) {
        gpu_.write_pages(changed, std::span<const u8>{vram_.data(), Vram::size});
    }
}

// Brings drawn pages back to the CPU's VRAM.
void GpuDrawing::bring_back(const VramPages& pages) {
    VramPages wanted;
    wanted.pages = pages.pages & drawn_.pages;
    if (wanted.empty()) {
        return;
    }
    flush();
    gpu_.read_pages(wanted, std::span<u8>{vram_.data(), Vram::size});
    for (u32 page = 0; page < VramPages::count; ++page) {
        if (wanted.pages.test(page)) {
            std::memcpy(gpu_copy_.data() + page * page_bytes, vram_.data() + page * page_bytes,
                        page_bytes);
        }
    }
    drawn_.pages &= ~wanted.pages;
    nothing_drawn_.store(drawn_.empty(), std::memory_order_release);
}

void GpuDrawing::bring_everything_back() {
    flush();
    bring_back(drawn_);
    gpu_.submit();
    cpu_owns_.store(true, std::memory_order_release);
}

void GpuDrawing::draw(const GsPrimitive& primitive, const std::shared_ptr<const GsClut>& clut) {
    if (needs_cpu(primitive)) {
        bring_everything_back();
        software_.draw(primitive, vram_, *clut);
        return;
    }
    make_gpu_current();

    const VramPages& targets = targets_of(primitive);
    const VramPages& reads = reads_of(primitive);

    // One that samples its own targets reads them as they were before it began, from a copy
    // made after everything before it, in a batch of its own.
    if (reads.overlaps(targets) && samples_own_targets(primitive)) {
        flush();
        gpu_.snapshot(reads);
        GpuPrimitive alone = *gpu_primitive_of(primitive, 0);
        alone.flags |= GpuPrimitive::textures_from_snapshot;
        const GsClut copy = *clut;
        gpu_.draw(std::span{&alone, 1}, std::span{&copy, 1});
        drawn_.add(targets);
        nothing_drawn_.store(false, std::memory_order_release);
        return;
    }
    const bool reads_drawn = reads.overlaps(drawn_pages_);
    const bool moves_target = !batch_primitives_.empty() &&
                              !same_targets(batch_primitives_.front(), primitive) &&
                              targets.overlaps(drawn_pages_);
    // Drawing over a page that one before it in the batch samples would race with that sampling,
    // as the batch's tiles run at once, so the page changes after it, as on a PS2.
    const bool draws_read = targets.overlaps(read_pages_);
    if (reads_drawn || moves_target || draws_read || batch_.size() >= most_in_a_batch) {
        flush();
    }

    // Each CLUT goes in the batch once.
    const auto found = std::ranges::find(clut_pointers_, clut);
    const auto clut_index = static_cast<u32>(found - clut_pointers_.begin());
    if (found == clut_pointers_.end()) {
        clut_pointers_.push_back(clut);
        cluts_.push_back(*clut);
    }
    batch_.push_back(*gpu_primitive_of(primitive, clut_index));
    batch_primitives_.push_back(primitive);
    drawn_pages_.add(targets);
    read_pages_.add(reads);
    drawn_.add(targets);
    nothing_drawn_.store(false, std::memory_order_release);
}

// An upload lands in the GPU's VRAM and the CPU's alike, so pages the GPU hasn't drawn stay the
// same in both.
void GpuDrawing::upload(const GsUpload& upload) {
    make_gpu_current();
    // It lands now, before the batch is drawn, unless the batch draws or reads its pages.
    if (upload.pages.overlaps(drawn_pages_) || upload.pages.overlaps(read_pages_)) {
        flush();
    }
    gpu_.upload(upload);
    upload.apply(vram_);
    for (u32 page = 0; page < VramPages::count; ++page) {
        if (upload.pages.pages.test(page) && !drawn_.pages.test(page)) {
            std::memcpy(gpu_copy_.data() + page * page_bytes, vram_.data() + page * page_bytes,
                        page_bytes);
        }
    }
}

void GpuDrawing::load_clut(const GsClutLoad& load) {
    if (load.pages.overlaps(drawn_pages_)) {
        flush();
    }
    bring_back(load.pages);
    load.apply(vram_);
}

void GpuDrawing::flush() {
    if (batch_.empty()) {
        return;
    }
    gpu_.draw(batch_, cluts_);
    // The GPU starts on it now, so that by the time the CPU needs the results, little is left.
    gpu_.kick();
    batch_.clear();
    batch_primitives_.clear();
    clut_pointers_.clear();
    cluts_.clear();
    drawn_pages_ = {};
    read_pages_ = {};
}
