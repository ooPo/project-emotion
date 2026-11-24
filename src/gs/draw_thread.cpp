#include "gs/draw_thread.h"

#include "common/bits.h"
#include "common/thread_name.h"

#include <algorithm>
#include <charconv>
#include <cstdlib>
#include <string_view>
#include <utility>

namespace {

constexpr u32 most_bands = 8;
// The drawing thread takes everything queued at once and sleeps when it's done, so a wake for
// each job was a system call for nearly every primitive. It's woken when this many are waiting,
// and before anything waits for it.
constexpr std::size_t jobs_per_wake = 32;
constexpr u32 threads_left_for_the_rest = 2;

} // namespace

u32 GsDrawThread::default_bands() {
    if (const char* text = std::getenv("PS2EMU_GS_THREADS")) {
        const std::string_view value{text};
        u32 bands = 0;
        if (std::from_chars(value.data(), value.data() + value.size(), bands).ec == std::errc{} &&
            bands > 0) {
            return std::min(bands, 64u);
        }
    }

    const u32 host = std::thread::hardware_concurrency();
    return std::clamp(host > threads_left_for_the_rest ? host - threads_left_for_the_rest : 1u, 1u,
                      most_bands);
}

GsDrawThread::GsDrawThread(GsRenderer& renderer, Vram& vram, u32 bands)
    : renderer_{&renderer}, vram_{vram}, bands_{std::max(bands, 1u)} {
    for (u32 band = 1; band < bands_; ++band) {
        helpers_.emplace_back([this, band](const std::stop_token& stop) {
            name_this_thread("draw band " + std::to_string(band));
            help(stop, band);
        });
    }
    thread_ = std::jthread{[this](const std::stop_token& stop) {
        name_this_thread("draw");
        run(stop);
    }};
}

GsDrawThread::~GsDrawThread() {
    thread_.request_stop();
    work_ready_.notify_all();
    thread_.join();
    for (std::jthread& helper : helpers_) {
        helper.request_stop();
    }
    segment_ready_.notify_all();
}

// Waits first while too much is in flight, as GsDrawing says.
void GsDrawThread::enqueue(Job job) {
    bool wake = false;
    {
        std::unique_lock lock{mutex_};
        if (submitted_ - completed_ >= most_in_flight) {
            const auto started = std::chrono::steady_clock::now();
            work_ready_.notify_one();
            done_.wait(lock, [this] { return submitted_ - completed_ < most_in_flight; });
            waiting_ += std::chrono::steady_clock::now() - started;
        }
        queue_.push_back(std::move(job));
        wake = queue_.size() == jobs_per_wake;
    }
    ++submitted_;
    if (wake) {
        work_ready_.notify_one();
    }
}

void GsDrawThread::submit(const GsPrimitive& primitive, std::shared_ptr<const GsClut> clut) {
    enqueue({primitive, std::move(clut), nullptr, nullptr, nullptr});
}

void GsDrawThread::submit(std::shared_ptr<const GsUpload> upload) {
    enqueue({{}, nullptr, std::move(upload), nullptr, nullptr});
}

void GsDrawThread::submit(std::shared_ptr<const GsClutLoad> load) {
    enqueue({{}, nullptr, nullptr, std::move(load), nullptr});
}

void GsDrawThread::submit(Task task, const VramPages& pages) {
    enqueue({{}, nullptr, nullptr, nullptr, std::make_shared<const Task>(std::move(task)), pages});
}

void GsClutLoad::apply(const Vram& vram) const {
    *to = *from;
    load_gs_clut(*to, vram, tex0, texclut);
}

namespace {

// The CLUT's position in memory for each entry. CSM1 arranges 256 entries in a 16x16 square with
// two index bits swapped, and 16 entries in an 8x2 rectangle. CSM2 is a plain row.
u32 clut_entry(const VramView& view, u32 index, bool four_bit, u64 tex0, u64 texclut) {
    if (bit(tex0, 55)) {
        const u32 x = static_cast<u32>(bits(texclut, 11, 6)) * 16 + index;
        const auto y = static_cast<u32>(bits(texclut, 21, 12));
        return view.read(x, y);
    }
    if (four_bit) {
        return view.read(index & 7, index >> 3);
    }
    const u32 swapped = (index & 0xE7) | ((index & 0x08) << 1) | ((index & 0x10) >> 1);
    return view.read(swapped & 0xF, swapped >> 4);
}

} // namespace

// Many games load a CLUT for nearly every primitive, so this looks up where it lives once.
void load_gs_clut(GsClut& clut, const Vram& vram, u64 tex0, u64 texclut) {
    const auto psm = static_cast<Psm>(bits(tex0, 25, 20));
    const bool four_bit = psm == Psm::T4 || psm == Psm::T4hl || psm == Psm::T4hh;
    const auto base = static_cast<u32>(bits(tex0, 50, 37));
    const auto format = static_cast<Psm>(bits(tex0, 54, 51));
    const u32 width = bit(tex0, 55) ? static_cast<u32>(bits(texclut, 5, 0)) : 1;
    const VramView view = vram.view(format, base, width);

    if (four_bit) {
        const u32 offset = static_cast<u32>(bits(tex0, 60, 56)) * 16;
        for (u32 i = 0; i < 16; ++i) {
            clut[(offset + i) & 0xFF] = clut_entry(view, i, true, tex0, texclut);
        }
    } else {
        for (u32 i = 0; i < clut.size(); ++i) {
            clut[i] = clut_entry(view, i, false, tex0, texclut);
        }
    }
}

void GsUpload::apply(Vram& vram) const {
    constexpr u32 coordinate_range = 2048;
    VramSurface surface = vram.surface(psm, base, width);
    u32 column = x;
    u32 row = y;

    // A row at a time, split where it wraps past the coordinates' range. A pixel past the
    // area's width, as with a width of 0, goes alone, and the next starts a row.
    for (std::size_t done = 0; done < pixels.size();) {
        const u32 at_x = (left + column) % coordinate_range;
        const auto count = static_cast<u32>(
            std::min<std::size_t>({column < columns ? columns - column : 1, coordinate_range - at_x,
                                   pixels.size() - done}));
        surface.write_row(at_x, (top + row) % coordinate_range, count, pixels.data() + done);
        done += count;
        column += count;
        if (column >= columns) {
            column = 0;
            ++row;
        }
    }
}

void GsDrawThread::finish() {
    if (submitted_ == 0) {
        return;
    }

    const auto started = std::chrono::steady_clock::now();
    work_ready_.notify_one();
    std::unique_lock lock{mutex_};
    done_.wait(lock, [this] { return completed_ == submitted_; });
    waiting_ += std::chrono::steady_clock::now() - started;

    submitted_ = 0;
    completed_ = 0;
}

// Takes everything waiting at once, so that a busy GS doesn't lock for every primitive.
void GsDrawThread::run(const std::stop_token& stop) {
    std::vector<Job> batch;

    for (;;) {
        {
            std::unique_lock lock{mutex_};
            if (!work_ready_.wait(lock, stop, [this] { return !queue_.empty(); })) {
                return;
            }
            std::swap(batch, queue_);
        }

        draw_batch(batch);

        {
            const std::lock_guard lock{mutex_};
            completed_ += batch.size();
        }
        done_.notify_all();
        batch.clear();
    }
}

void GsDrawThread::draw_batch(std::span<const Job> batch) {
    if (bands_ == 1 || !renderer_->draws_in_bands()) {
        const auto started = std::chrono::steady_clock::now();
        for (std::size_t i = 0; i < batch.size(); ++i) {
            if (!batch[i].draws()) {
                batch[i].apply(vram_);
            } else {
                renderer_->draw(batch[i].primitive, vram_, *batch[i].clut);
            }
        }
        count_drawing(started);
        return;
    }

    std::size_t start = 0;
    VramPages drawn_pages; // What the segment's draws so far write, and read as texture
    VramPages read_pages;

    const auto flush = [&](std::size_t end) {
        if (end > start) {
            draw_segment(batch.subspan(start, end - start));
        }
        start = end;
        drawn_pages = {};
        read_pages = {};
    };

    for (std::size_t i = 0; i < batch.size(); ++i) {
        const GsPrimitive& primitive = batch[i].primitive;

        // An upload or CLUT load happens now, before the segment is drawn, unless the draws
        // already in the segment touch its pages, in which case they're drawn first. Draws in the
        // segment after it see what it did, as they would in order.
        if (const Job& job = batch[i]; !job.draws()) {
            const bool conflicts = job.upload ? job.upload->pages.overlaps(drawn_pages) ||
                                                    job.upload->pages.overlaps(read_pages)
                                   : job.clut_load ? job.clut_load->pages.overlaps(drawn_pages)
                                                   : job.pages.overlaps(drawn_pages);
            if (conflicts) {
                flush(i);
            }
            const auto started = std::chrono::steady_clock::now();
            job.apply(vram_);
            count_drawing(started);
            continue;
        }

        // Targets that alias, or Z that folds under a 16-bit frame (z_folded()), share bytes
        // between rows that different bands draw, so one thread draws them whole, in order.
        if (targets_alias(primitive) || (bit(primitive.test, 16) != 0 && z_folded(primitive))) {
            flush(i);
            const auto started = std::chrono::steady_clock::now();
            renderer_->draw(primitive, vram_, *batch[i].clut);
            count_drawing(started);
            start = i + 1;
            continue;
        }

        // One that samples its own targets reads them as they were before it began, from a
        // copy, which also keeps one band from reading what another is writing.
        if (samples_own_targets(primitive)) {
            flush(i);
            copy_pages(snapshot_, vram_, texture_reads(primitive));
            renderer_->read_textures_from(&snapshot_);
            draw_segment(batch.subspan(i, 1));
            renderer_->read_textures_from(nullptr);
            start = i + 1;
            continue;
        }

        VramPages targets = drawn_frame_pages(primitive);
        targets.add(drawn_z_pages(primitive));

        const bool reads_drawn =
            primitive.textured && texture_reads(primitive).overlaps(drawn_pages);
        const bool moves_target = i > start && !same_targets(batch[start].primitive, primitive) &&
                                  targets.overlaps(drawn_pages);
        // Each band reads a texture anywhere, but writes only its own rows, so one band could
        // draw this over what another hasn't yet read for a primitive before it.
        const bool overwrites_read = targets.overlaps(read_pages);

        if (reads_drawn || moves_target || overwrites_read) {
            flush(i);
        }
        drawn_pages.add(targets);
        if (primitive.textured) {
            read_pages.add(texture_reads(primitive));
        }
    }
    flush(batch.size());
}

// The drawing thread takes band 0, and the helpers the rest.
void GsDrawThread::draw_segment(std::span<const Job> segment) {
    {
        const std::lock_guard lock{segment_mutex_};
        segment_ = segment;
        helpers_left_ = bands_ - 1;
        ++segment_number_;
    }
    segment_ready_.notify_all();

    const auto started = std::chrono::steady_clock::now();
    for (std::size_t i = 0; i < segment.size(); ++i) {
        if (segment[i].draws()) {
            renderer_->draw_band(segment[i].primitive, vram_, *segment[i].clut, GsBand{0, bands_});
        }
    }
    count_drawing(started);

    std::unique_lock lock{segment_mutex_};
    segment_done_.wait(lock, [this] { return helpers_left_ == 0; });
}

void GsDrawThread::help(const std::stop_token& stop, u32 band) {
    u64 seen = 0;

    for (;;) {
        std::span<const Job> segment;
        {
            std::unique_lock lock{segment_mutex_};
            if (!segment_ready_.wait(lock, stop, [&] { return segment_number_ != seen; })) {
                return;
            }
            seen = segment_number_;
            segment = segment_;
        }

        const auto started = std::chrono::steady_clock::now();
        for (std::size_t i = 0; i < segment.size(); ++i) {
            if (segment[i].draws()) {
                renderer_->draw_band(segment[i].primitive, vram_, *segment[i].clut,
                                     GsBand{band, bands_});
            }
        }
        count_drawing(started);

        {
            const std::lock_guard lock{segment_mutex_};
            --helpers_left_;
        }
        segment_done_.notify_one();
    }
}
