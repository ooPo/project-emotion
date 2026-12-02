#include "gs/vulkan/gpu_drawing.h"

#include "common/bits.h"
#include "common/host_time.h"
#include "common/thread_name.h"

#include <algorithm>
#include <cstring>
#include <span>

namespace {

constexpr std::size_t most_in_a_batch = 2048;
constexpr std::size_t page_bytes = Vram::size / VramPages::count;
// How often a thread with tasks set aside and nothing else to do looks for their pages.
constexpr std::chrono::microseconds set_aside_poll{200};

} // namespace

GpuDrawing::GpuDrawing(std::unique_ptr<VulkanContext> context, Vram& vram)
    : context_{std::move(context)}, gpu_{*context_}, vram_{vram} {
    for (u32 slot = GpuVram::clut_slots; slot-- > 0;) {
        free_clut_slots_.push_back(slot);
    }
    thread_ = std::jthread{[this](const std::stop_token& stop) {
        name_this_thread("gpu");
        run(stop);
    }};
    preparer_ = std::jthread{[this](const std::stop_token& stop) {
        name_this_thread("gpu prepare");
        prepare(stop);
    }};
}

GpuDrawing::~GpuDrawing() {
    preparer_.request_stop();
    prepare_ready_.notify_all();
    preparer_.join();
    thread_.request_stop();
    work_ready_.notify_all();
    thread_.join();
}

// --- The GS's side ---

// Waits first while too much is in flight, as GsDrawing says.
void GpuDrawing::enqueue(Job job) {
    // Looked at without the lock, which the other two threads hold in turn: the count only
    // rises, so at worst this waits where it needn't quite have.
    if (submitted_ - completed_.load(std::memory_order_acquire) >= most_in_flight) {
        std::unique_lock lock{mutex_};
        const auto started = ::HostTime::now();
        done_.wait(lock, [this] { return submitted_ - completed_ < most_in_flight; });
        waiting_ += ::HostTime::now() - started;
    }
    // Anything but a draw goes straight to the drawing thread when the preparing thread has
    // nothing in hand, as everything before it has then gone on: a wait for drawing to finish
    // would otherwise wake two sleeping threads in turn where it used to wake one.
    // The preparing thread is woken only if it's asleep, which it puts off for a moment after
    // its last job: a wake for every draw cost the GS's thread more than handing the draw over.
    bool wake = false;
    bool direct = false;
    {
        const std::lock_guard lock{prepare_mutex_};
        direct = job.kind != Job::Kind::draw && to_prepare_.empty() && !preparer_busy_;
        if (!direct) {
            to_prepare_.push_back(std::move(job));
            waiting_to_prepare_.store(to_prepare_.size(), std::memory_order_release);
            wake = preparer_asleep_;
        }
    }
    ++submitted_;
    if (direct) {
        {
            const std::lock_guard lock{mutex_};
            queue_.push_back(std::move(job));
        }
        work_ready_.notify_one();
    } else if (wake) {
        prepare_ready_.notify_one();
    }
}

// Draws go on a few at a time, so that the drawing thread isn't kept waiting for a long run of
// them to be ready.
void GpuDrawing::prepare(const std::stop_token& stop) {
    constexpr std::size_t at_a_time = 64;
    std::vector<Job> jobs;
    std::vector<GpuPrimitive> ready;
    for (;;) {
        // More usually comes within microseconds, so it looks for a moment before sleeping.
        constexpr int looks_before_sleeping = 4096;
        for (int look = 0; look < looks_before_sleeping &&
                           waiting_to_prepare_.load(std::memory_order_acquire) == 0;
             ++look) {
            relax_cpu();
        }
        {
            std::unique_lock lock{prepare_mutex_};
            preparer_asleep_ = true;
            const bool woken =
                prepare_ready_.wait(lock, stop, [this] { return !to_prepare_.empty(); });
            preparer_asleep_ = false;
            if (!woken) {
                return;
            }
            std::swap(jobs, to_prepare_);
            waiting_to_prepare_.store(0, std::memory_order_release);
            preparer_busy_ = true;
        }
        for (std::size_t from = 0; from < jobs.size(); from += at_a_time) {
            const std::size_t to = std::min(jobs.size(), from + at_a_time);
            const auto started = ::HostTime::now();
            ready.clear();
            for (std::size_t i = from; i < to; ++i) {
                Job& job = jobs[i];
                if (job.kind == Job::Kind::draw && !targets_alias(job.primitive)) {
                    job.prepared = static_cast<u32>(ready.size());
                    ready.push_back(*gpu_primitive_of(job.primitive, 0));
                }
            }
            preparing_.fetch_add((::HostTime::now() - started).count(), std::memory_order_relaxed);
            {
                const std::lock_guard lock{mutex_};
                const auto base = static_cast<u32>(queue_prepared_.size());
                queue_prepared_.insert(queue_prepared_.end(), ready.begin(), ready.end());
                for (std::size_t i = from; i < to; ++i) {
                    if (jobs[i].prepared != Job::not_prepared) {
                        jobs[i].prepared += base;
                    }
                    queue_.push_back(std::move(jobs[i]));
                }
            }
            work_ready_.notify_one();
        }
        jobs.clear();
        {
            const std::lock_guard lock{prepare_mutex_};
            preparer_busy_ = false;
        }
    }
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
    enqueue({Job::Kind::task,
             {},
             nullptr,
             nullptr,
             nullptr,
             std::make_shared<const Task>(std::move(task)),
             pages});
}

void GpuDrawing::settle() {
    const auto started = ::HostTime::now();
    std::unique_lock lock{mutex_};
    done_.wait(lock, [this] { return completed_ == submitted_; });
    submitted_ = 0;
    completed_ = 0;
    waiting_ += ::HostTime::now() - started;
}

void GpuDrawing::finish() {
    const auto started = ::HostTime::now();
    enqueue({Job::Kind::finish, {}, nullptr, nullptr, nullptr});
    std::unique_lock lock{mutex_};
    done_.wait(lock, [this] { return completed_ == submitted_; });
    submitted_ = 0;
    completed_ = 0;
    waiting_ += ::HostTime::now() - started;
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
    return {std::chrono::nanoseconds{drawing_.load(std::memory_order_relaxed)}, waiting_, 1,
            std::chrono::nanoseconds{preparing_.load(std::memory_order_relaxed)}};
}

// --- The drawing thread ---

// Takes everything waiting at once, so that a busy GS doesn't lock for every primitive.
void GpuDrawing::run(const std::stop_token& stop) {
    std::vector<Job> jobs;
    std::vector<GpuPrimitive> prepared;
    for (;;) {
        {
            std::unique_lock lock{mutex_};
            if (set_aside_.empty()) {
                if (!work_ready_.wait(lock, stop, [this] { return !queue_.empty(); })) {
                    return;
                }
            } else if (!work_ready_.wait_for(lock, stop, set_aside_poll,
                                             [this] { return !queue_.empty(); })) {
                if (stop.stop_requested()) {
                    return;
                }
                lock.unlock();
                const auto started = ::HostTime::now();
                const std::size_t ran = run_set_aside(false);
                drawing_.fetch_add((::HostTime::now() - started).count(),
                                   std::memory_order_relaxed);
                if (ran != 0) {
                    {
                        const std::lock_guard done_lock{mutex_};
                        completed_ += ran;
                    }
                    done_.notify_all();
                }
                continue;
            }
            std::swap(jobs, queue_);
            std::swap(prepared, queue_prepared_);
        }
        const auto started = ::HostTime::now();
        std::size_t done = 0;
        for (const Job& job : jobs) {
            ++done;
            switch (job.kind) {
            case Job::Kind::draw:
                draw(job.primitive, job.clut,
                     job.prepared != Job::not_prepared ? &prepared[job.prepared] : nullptr);
                break;
            case Job::Kind::upload: upload(*job.upload); break;
            case Job::Kind::clut_load: load_clut(*job.clut_load); break;
            case Job::Kind::finish: bring_everything_back(); break;
            case Job::Kind::task:
                if (!run_task(job)) {
                    --done; // It counts once it runs
                }
                break;
            }
        }
        done += run_set_aside(false);
        drawing_.fetch_add((::HostTime::now() - started).count(), std::memory_order_relaxed);
        {
            const std::lock_guard lock{mutex_};
            completed_ += done;
        }
        done_.notify_all();
        jobs.clear();
        prepared.clear();
    }
}

bool GpuDrawing::run_task(const Job& job) {
    if (set_aside_.empty() && !job.pages.overlaps(drawn_)) {
        (*job.task)(vram_);
        return true;
    }
    std::size_t copy = no_copy;
    if (!job.pages.empty()) {
        // Lines of one picture read the same pages, which nothing has drawn over since. The latest
        // copy keeps them until another copy is taken into it, whether or not tasks still read it.
        const bool reusable = latest_copy_ != no_copy &&
                              (job.pages.pages & ~copies_[latest_copy_].pages.pages).none() &&
                              !job.pages.overlaps(written_since_copy_);
        copy = reusable ? latest_copy_ : snapshot(job.pages);
        ++copies_[copy].users;
    }
    set_aside_.push_back({job.task, copy});
    return false;
}

// Takes a copy of these pages as they are now, among the draws: the GPU's read back once the
// batch so far is drawn, and the CPU's at once. Waits for tasks set aside before it if every copy
// is in use.
std::size_t GpuDrawing::snapshot(const VramPages& pages) {
    // Any copy no task reads, the latest included, since this one replaces it.
    auto free = std::ranges::find_if(copies_, [](const Copy& copy) { return copy.users == 0; });
    while (free == copies_.end()) {
        const std::size_t ran = run_set_aside(true);
        {
            const std::lock_guard lock{mutex_};
            completed_ += ran;
        }
        done_.notify_all();
        free = std::ranges::find_if(copies_, [](const Copy& copy) { return copy.users == 0; });
    }
    Copy& copy = *free;
    VramPages on_gpu;
    on_gpu.pages = pages.pages & drawn_.pages;
    for (u32 page = 0; page < VramPages::count; ++page) {
        if (pages.pages.test(page) && !on_gpu.pages.test(page)) {
            std::memcpy(copy.vram.data() + page * page_bytes, vram_.data() + page * page_bytes,
                        page_bytes);
        }
    }
    copy.pages = pages;
    copy.reading = !on_gpu.empty();
    if (copy.reading) {
        flush();
        copy.read = gpu_.start_read(on_gpu);
    }
    latest_copy_ = static_cast<std::size_t>(free - copies_.begin());
    written_since_copy_ = {};
    return latest_copy_;
}

std::size_t GpuDrawing::run_set_aside(bool wait) {
    std::size_t ran = 0;
    while (!set_aside_.empty()) {
        const SetAside& next = set_aside_.front();
        if (next.copy != no_copy) {
            Copy& copy = copies_[next.copy];
            if (copy.reading) {
                if (!wait && !gpu_.read_landed(copy.read)) {
                    break;
                }
                gpu_.take_read(copy.read, std::span<u8>{copy.vram.data(), Vram::size});
                copy.reading = false;
            }
        }
        (*next.task)(next.copy != no_copy ? copies_[next.copy].vram : vram_);
        if (next.copy != no_copy) {
            --copies_[next.copy].users;
        }
        set_aside_.pop_front();
        ++ran;
    }
    return ran;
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
    // The GS reads its CLUTs only once nothing drawn is left on the GPU.
    if (drawn_.empty()) {
        bring_cluts_back();
    }
    nothing_drawn_.store(drawn_.empty(), std::memory_order_release);
}

void GpuDrawing::bring_everything_back() {
    flush();
    bring_back(drawn_);
    gpu_.submit();
    cpu_owns_.store(true, std::memory_order_release);
}

void GpuDrawing::draw(const GsPrimitive& primitive, const std::shared_ptr<const GsClut>& clut,
                      const GpuPrimitive* prepared) {
    if (needs_cpu(primitive)) {
        bring_everything_back();
        software_.draw(primitive, vram_, *clut);
        written_since_copy_.add(targets_of(primitive));
        return;
    }
    make_gpu_current();

    const VramPages& targets = targets_of(primitive);
    written_since_copy_.add(targets);
    const VramPages& reads = reads_of(primitive);

    // One that samples its own targets reads them as they were before it began, from a copy
    // made after everything before it, in a batch of its own.
    if (reads.overlaps(targets) && samples_own_targets(primitive)) {
        flush();
        gpu_.snapshot(reads);
        GpuPrimitive alone = *prepared;
        alone.flags |= GpuPrimitive::textures_from_snapshot;
        const GsClut copy = *clut;
        const auto found = on_gpu_cluts_.find(clut.get());
        const u32 slot = found != on_gpu_cluts_.end() ? found->second.slot : GpuVram::no_slot;
        gpu_.draw(std::span{&alone, 1}, std::span{&copy, 1}, std::span{&slot, 1});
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

    batch_.push_back(*prepared);
    batch_.back().clut_index = batch_clut(clut);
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
    if (upload.psm == Psm::Odd3f) {
        // Eight of its pixels land in one word and the last must win, which the shader's
        // invocations, in no order, can't promise: it's written here and its pages sent.
        bring_back(upload.pages);
        upload.apply(vram_);
        gpu_.write_pages(upload.pages, std::span<const u8>{vram_.data(), Vram::size});
    } else {
        gpu_.upload(upload);
        upload.apply(vram_);
    }
    written_since_copy_.add(upload.pages);
    for (u32 page = 0; page < VramPages::count; ++page) {
        if (upload.pages.pages.test(page) && !drawn_.pages.test(page)) {
            std::memcpy(gpu_copy_.data() + page * page_bytes, vram_.data() + page * page_bytes,
                        page_bytes);
        }
    }
}

// Each CLUT goes in the batch once.
u32 GpuDrawing::batch_clut(const std::shared_ptr<const GsClut>& clut) {
    const auto found = std::ranges::find(clut_pointers_, clut);
    if (found != clut_pointers_.end()) {
        return static_cast<u32>(found - clut_pointers_.begin());
    }
    const auto on_gpu = on_gpu_cluts_.find(clut.get());
    clut_pointers_.push_back(clut);
    cluts_.push_back(*clut);
    clut_slots_.push_back(on_gpu != on_gpu_cluts_.end() ? on_gpu->second.slot : GpuVram::no_slot);
    return static_cast<u32>(clut_pointers_.size() - 1);
}

// A CLUT read from pages the GPU has drawn is loaded there, rather than waiting for the pages to
// come back; so is a 4-bit load whose other entries are in one loaded there.
void GpuDrawing::load_clut(const GsClutLoad& load) {
    const auto psm = static_cast<Psm>(bits(load.tex0, 25, 20));
    const bool four_bit = psm == Psm::T4 || psm == Psm::T4hl || psm == Psm::T4hh;
    const auto from = on_gpu_cluts_.find(load.from.get());
    const bool from_on_gpu = from != on_gpu_cluts_.end();
    if (!load.pages.overlaps(drawn_) && !(four_bit && from_on_gpu)) {
        if (load.pages.overlaps(drawn_pages_)) {
            flush();
        }
        load.apply(vram_);
        return;
    }
    make_gpu_current();
    if (load.pages.overlaps(drawn_pages_)) {
        flush();
    }
    const u32 from_slot = four_bit && from_on_gpu ? from->second.slot : GpuVram::no_slot;
    const u32 slot = free_clut_slot();
    gpu_.load_clut(slot, load.tex0, load.texclut, from_slot, *load.from);
    on_gpu_cluts_[load.to.get()] = {load.to, slot};
}

// A slot whose CLUT nothing holds any more can be loaded again: what was recorded before reads it
// first. With none, every CLUT on the GPU comes back.
u32 GpuDrawing::free_clut_slot() {
    if (free_clut_slots_.empty()) {
        for (auto it = on_gpu_cluts_.begin(); it != on_gpu_cluts_.end();) {
            if (it->second.clut.use_count() == 1) {
                free_clut_slots_.push_back(it->second.slot);
                it = on_gpu_cluts_.erase(it);
            } else {
                ++it;
            }
        }
    }
    if (free_clut_slots_.empty()) {
        bring_cluts_back();
    }
    const u32 slot = free_clut_slots_.back();
    free_clut_slots_.pop_back();
    return slot;
}

void GpuDrawing::bring_cluts_back() {
    if (on_gpu_cluts_.empty()) {
        return;
    }
    flush();
    std::vector<u32> slots;
    std::vector<GsClut*> into;
    for (const auto& [key, entry] : on_gpu_cluts_) {
        slots.push_back(entry.slot);
        into.push_back(entry.clut.get());
        free_clut_slots_.push_back(entry.slot);
    }
    gpu_.read_cluts(slots, into);
    on_gpu_cluts_.clear();
}

void GpuDrawing::flush() {
    if (batch_.empty()) {
        return;
    }
    gpu_.draw(batch_, cluts_, clut_slots_);
    // The GPU starts on it now, so that by the time the CPU needs the results, little is left.
    gpu_.kick();
    batch_.clear();
    batch_primitives_.clear();
    clut_pointers_.clear();
    cluts_.clear();
    clut_slots_.clear();
    drawn_pages_ = {};
    read_pages_ = {};
}
