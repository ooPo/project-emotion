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
constexpr u32 threads_left_for_the_rest = 2;

VramPages frame_pages(const GsPrimitive& primitive) {
    const u32 lines = static_cast<u32>(bits(primitive.scissor, 58, 48)) + 1;
    return image_pages(static_cast<u32>(bits(primitive.frame, 8, 0)) * 32,
                       static_cast<u32>(bits(primitive.frame, 21, 16)), lines,
                       static_cast<Psm>(bits(primitive.frame, 29, 24)));
}

VramPages z_pages(const GsPrimitive& primitive) {
    if (bit(primitive.zbuf, 32)) {
        return {};
    }
    const u32 lines = static_cast<u32>(bits(primitive.scissor, 58, 48)) + 1;
    return image_pages(static_cast<u32>(bits(primitive.zbuf, 8, 0)) * 32,
                       static_cast<u32>(bits(primitive.frame, 21, 16)), lines,
                       static_cast<Psm>(bits(primitive.zbuf, 27, 24) | 0x30));
}

// Bands keep to their own rows only while every primitive draws to the same place. A different
// target overlapping the pages drawn so far could put one band's row on another band's bytes.
bool same_targets(const GsPrimitive& a, const GsPrimitive& b) {
    return bits(a.frame, 31, 0) == bits(b.frame, 31, 0) &&
           bits(a.zbuf, 31, 0) == bits(b.zbuf, 31, 0);
}

// A frame and Z buffer that share pages at different addresses mix up rows in one primitive.
bool targets_alias(const GsPrimitive& primitive) {
    return bits(primitive.frame, 8, 0) != bits(primitive.zbuf, 8, 0) &&
           frame_pages(primitive).overlaps(z_pages(primitive));
}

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
    : renderer_{&renderer}, vram_{vram}, bands_{std::max(bands, 1u)}, band_pixels_(bands_) {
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

void GsDrawThread::submit(const GsPrimitive& primitive, std::shared_ptr<const GsClut> clut) {
    {
        const std::lock_guard lock{mutex_};
        queue_.push_back({primitive, std::move(clut), nullptr, nullptr});
    }
    ++submitted_;
    work_ready_.notify_one();
}

void GsDrawThread::submit(std::shared_ptr<const GsUpload> upload) {
    {
        const std::lock_guard lock{mutex_};
        queue_.push_back({{}, nullptr, std::move(upload), nullptr});
    }
    ++submitted_;
    work_ready_.notify_one();
}

void GsDrawThread::submit(std::shared_ptr<const GsClutLoad> load) {
    {
        const std::lock_guard lock{mutex_};
        queue_.push_back({{}, nullptr, nullptr, std::move(load)});
    }
    ++submitted_;
    work_ready_.notify_one();
}

void GsClutLoad::apply(const Vram& vram) const {
    *to = *from;
    load_gs_clut(*to, vram, tex0, texclut);
}

namespace {

// The CLUT's position in memory for each entry. CSM1 arranges 256 entries in a 16x16 square with
// two index bits swapped, and 16 entries in an 8x2 rectangle. CSM2 is a plain row.
u32 clut_entry(const Vram& vram, u32 index, bool four_bit, u64 tex0, u64 texclut) {
    const auto base = static_cast<u32>(bits(tex0, 50, 37));
    const auto format = static_cast<Psm>(bits(tex0, 54, 51));

    if (bit(tex0, 55)) {
        const auto width = static_cast<u32>(bits(texclut, 5, 0));
        const u32 x = static_cast<u32>(bits(texclut, 11, 6)) * 16 + index;
        const auto y = static_cast<u32>(bits(texclut, 21, 12));
        return vram.read_pixel(format, base, width, x, y);
    }

    if (four_bit) {
        return vram.read_pixel(format, base, 1, index & 7, index >> 3);
    }

    const u32 swapped = (index & 0xE7) | ((index & 0x08) << 1) | ((index & 0x10) >> 1);
    return vram.read_pixel(format, base, 1, swapped & 0xF, swapped >> 4);
}

} // namespace

void load_gs_clut(GsClut& clut, const Vram& vram, u64 tex0, u64 texclut) {
    const auto psm = static_cast<Psm>(bits(tex0, 25, 20));
    const bool four_bit = psm == Psm::T4 || psm == Psm::T4hl || psm == Psm::T4hh;

    if (four_bit) {
        const u32 offset = static_cast<u32>(bits(tex0, 60, 56)) * 16;
        for (u32 i = 0; i < 16; ++i) {
            clut[(offset + i) & 0xFF] = clut_entry(vram, i, true, tex0, texclut);
        }
    } else {
        for (u32 i = 0; i < clut.size(); ++i) {
            clut[i] = clut_entry(vram, i, false, tex0, texclut);
        }
    }
}

void GsUpload::apply(Vram& vram) const {
    constexpr u32 coordinate_range = 2048;
    VramSurface surface = vram.surface(psm, base, width);
    u32 column = x;
    u32 row = y;

    for (const u32 pixel : pixels) {
        surface.write((left + column) % coordinate_range, (top + row) % coordinate_range, pixel);
        if (++column >= columns) {
            column = 0;
            ++row;
        }
    }
}

std::vector<u64> GsDrawThread::finish() {
    if (submitted_ == 0) {
        return {};
    }

    const auto started = std::chrono::steady_clock::now();
    std::unique_lock lock{mutex_};
    done_.wait(lock, [this] { return completed_ == submitted_; });
    waiting_ += std::chrono::steady_clock::now() - started;

    submitted_ = 0;
    completed_ = 0;
    return std::exchange(pixels_, {});
}

// Takes everything waiting at once, so that a busy GS doesn't lock for every primitive.
void GsDrawThread::run(const std::stop_token& stop) {
    std::vector<Job> batch;
    std::vector<u64> drawn;

    for (;;) {
        {
            std::unique_lock lock{mutex_};
            if (!work_ready_.wait(lock, stop, [this] { return !queue_.empty(); })) {
                return;
            }
            std::swap(batch, queue_);
        }

        drawn.assign(batch.size(), 0);
        draw_batch(batch, drawn);

        {
            const std::lock_guard lock{mutex_};
            pixels_.insert(pixels_.end(), drawn.begin(), drawn.end());
            completed_ += drawn.size();
        }
        done_.notify_all();
        batch.clear();
    }
}

void GsDrawThread::draw_batch(std::span<const Job> batch, std::vector<u64>& drawn) {
    if (bands_ == 1 || !renderer_->draws_in_bands()) {
        const auto started = std::chrono::steady_clock::now();
        for (std::size_t i = 0; i < batch.size(); ++i) {
            if (!batch[i].draws()) {
                batch[i].apply(vram_);
            } else {
                drawn[i] = renderer_->draw(batch[i].primitive, vram_, *batch[i].clut);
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
            draw_segment(batch.subspan(start, end - start),
                         std::span{drawn}.subspan(start, end - start));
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
                                              : job.clut_load->pages.overlaps(drawn_pages);
            if (conflicts) {
                flush(i);
            }
            const auto started = std::chrono::steady_clock::now();
            job.apply(vram_);
            count_drawing(started);
            continue;
        }

        if (targets_alias(primitive)) {
            flush(i);
            const auto started = std::chrono::steady_clock::now();
            drawn[i] = renderer_->draw(primitive, vram_, *batch[i].clut);
            count_drawing(started);
            start = i + 1;
            continue;
        }

        VramPages targets = frame_pages(primitive);
        targets.add(z_pages(primitive));

        const bool reads_drawn =
            primitive.textured &&
            texture_pages(primitive.tex0, primitive.tex1).overlaps(drawn_pages);
        const bool moves_target = i > start && !same_targets(batch[start].primitive, primitive) &&
                                  targets.overlaps(drawn_pages);

        if (reads_drawn || moves_target) {
            flush(i);
        }
        drawn_pages.add(targets);
        if (primitive.textured) {
            read_pages.add(texture_pages(primitive.tex0, primitive.tex1));
        }
    }
    flush(batch.size());
}

// The drawing thread takes band 0, and the helpers the rest.
void GsDrawThread::draw_segment(std::span<const Job> segment, std::span<u64> drawn) {
    {
        const std::lock_guard lock{segment_mutex_};
        segment_ = segment;
        for (std::vector<u64>& pixels : band_pixels_) {
            pixels.assign(segment.size(), 0);
        }
        helpers_left_ = bands_ - 1;
        ++segment_number_;
    }
    segment_ready_.notify_all();

    const auto started = std::chrono::steady_clock::now();
    for (std::size_t i = 0; i < segment.size(); ++i) {
        if (segment[i].draws()) {
            band_pixels_[0][i] = renderer_->draw_band(segment[i].primitive, vram_, *segment[i].clut,
                                                      GsBand{0, bands_});
        }
    }
    count_drawing(started);

    std::unique_lock lock{segment_mutex_};
    segment_done_.wait(lock, [this] { return helpers_left_ == 0; });

    for (std::size_t i = 0; i < segment.size(); ++i) {
        u64 total = 0;
        for (const std::vector<u64>& pixels : band_pixels_) {
            total += pixels[i];
        }
        drawn[i] = total;
    }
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
        std::vector<u64>& pixels = band_pixels_[band];
        for (std::size_t i = 0; i < segment.size(); ++i) {
            if (segment[i].draws()) {
                pixels[i] = renderer_->draw_band(segment[i].primitive, vram_, *segment[i].clut,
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
