#include "gs/draw_thread.h"

#include <utility>

GsDrawThread::GsDrawThread(GsRenderer& renderer, Vram& vram)
    : renderer_{&renderer}, vram_{vram},
      thread_{[this](const std::stop_token& stop) { run(stop); }} {}

GsDrawThread::~GsDrawThread() {
    thread_.request_stop();
    work_ready_.notify_all();
}

void GsDrawThread::submit(const GsPrimitive& primitive, std::shared_ptr<const GsClut> clut) {
    {
        const std::lock_guard lock{mutex_};
        queue_.push_back({primitive, std::move(clut)});
    }
    ++submitted_;
    work_ready_.notify_one();
}

std::vector<u64> GsDrawThread::finish() {
    if (submitted_ == 0) {
        return {};
    }

    std::unique_lock lock{mutex_};
    done_.wait(lock, [this] { return completed_ == submitted_; });

    submitted_ = 0;
    completed_ = 0;
    return std::exchange(pixels_, {});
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

        std::vector<u64> drawn;
        drawn.reserve(batch.size());
        for (const Job& job : batch) {
            drawn.push_back(renderer_->draw(job.primitive, vram_, *job.clut));
        }

        {
            const std::lock_guard lock{mutex_};
            pixels_.insert(pixels_.end(), drawn.begin(), drawn.end());
            completed_ += drawn.size();
        }
        done_.notify_all();
        batch.clear();
    }
}
