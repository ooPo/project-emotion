#include "iop/dvd_timing.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

namespace {

constexpr u32 block_sectors = 16;
constexpr u32 window_sectors = 64;
constexpr u32 window_step = 32;

// A command's own time, and the transfer's for each sector: a sector read again takes 1.1 ms,
// and 16 from the drive's buffer 2.0.
constexpr double command_ms = 1.0;
constexpr double transfer_ms_per_sector = 0.062;

// A read outside the window, by how far it is from where the drive was, in sectors. Even one
// just past the window waits for the disc to come round.
constexpr double nearest_seek_ms = 55.0;
constexpr std::array<std::pair<double, double>, 8> seeks = {{{64, 47.0},
                                                             {256, 74.0},
                                                             {1024, 74.0},
                                                             {4096, 88.0},
                                                             {16384, 110.0},
                                                             {65536, 133.0},
                                                             {262144, 169.0},
                                                             {524288, 201.0}}};

// A single-layer DVD's data runs from a radius of 24 mm to 58 mm. The drive turns at a constant
// speed, so its rate is in proportion to the radius: 8.4 MB/s at 24.5 mm, 10.6 at 30.7 and 13.3
// at 35.8. Outside those, it isn't measured, so the rate stays at the nearest.
constexpr double inner_mm = 24.0;
constexpr double outer_mm = 58.0;
constexpr double layer_sectors = 2'295'104;
constexpr double megabytes_per_second_per_mm = 0.353;
constexpr double least_measured_mm = 24.5;
constexpr double most_measured_mm = 35.8;

// The seek curve, without the floor a read's miss has.
double curve_ms(u32 distance) {
    const double d = std::max<double>(distance, seeks.front().first);
    for (std::size_t i = 1; i < seeks.size(); ++i) {
        if (d <= seeks[i].first) {
            const auto [d0, t0] = seeks[i - 1];
            const auto [d1, t1] = seeks[i];
            const double f = (std::log2(d) - std::log2(d0)) / (std::log2(d1) - std::log2(d0));
            return t0 + f * (t1 - t0);
        }
    }
    return seeks.back().second;
}

double seek_ms(u32 distance) {
    return std::max(nearest_seek_ms, curve_ms(distance));
}

// A seek on its own, N command 0x05, takes 45 ms less than a read's, the rotation and the
// window's filling a read waits for, and 8.5 ms at least: 8.5 ms for 15 sectors, 23 for 983, 126
// for 300,000.
constexpr double seek_saving_ms = 45.0;
constexpr double shortest_seek_command_ms = 8.5;

// A dual-layer disc's second layer runs back from the outside, so its sectors' radii are those
// of the first layer's, in the other order.
double sector_ms(u32 sector, u32 layer_start) {
    double along = sector;
    if (layer_start != 0 && sector >= layer_start) {
        along = std::max(0.0, static_cast<double>(layer_start) - 1 - (sector - layer_start));
    }
    const double mm = std::sqrt(inner_mm * inner_mm + (outer_mm * outer_mm - inner_mm * inner_mm) *
                                                          along / layer_sectors);
    const double rate = megabytes_per_second_per_mm *
                        std::clamp(mm, least_measured_mm, most_measured_mm) * 1024 * 1024;
    return 2048 / rate * 1000;
}

u64 cycles(double ms) {
    return static_cast<u64>(std::llround(ms * DvdTiming::cycles_per_millisecond));
}

} // namespace

u64 DvdTiming::seek(u64 now, u32 sector) {
    const u32 from = valid_ ? position_ : 0;
    const u32 distance = sector > from ? sector - from : from - sector;
    const u64 done =
        now + cycles(std::max(shortest_seek_command_ms, curve_ms(distance) - seek_saving_ms));
    valid_ = true;
    anchor_ = end_ = position_ = sector;
    position_time_ = done;
    last_start_ = sector;
    last_count_ = 0;
    return done;
}

u64 DvdTiming::read(u64 now, u32 start, u32 count, u32 layer_start) {
    const u64 per_sector = cycles(sector_ms(position_, layer_start));

    // The drive has read on since it was last asked, until the window's end.
    if (valid_ && now > position_time_ && position_ < end_) {
        const u64 sectors = std::min<u64>((now - position_time_) / per_sector, end_ - position_);
        position_ += static_cast<u32>(sectors);
        position_time_ += sectors * per_sector;
    }

    // Reading again what the last read had, or going back, misses, unless it's the same read.
    const bool repeat = start == last_start_ && count == last_count_;
    const bool backwards = start < last_start_ + last_count_ && !repeat;
    const u32 moved_end = anchor_ + window_sectors + (start - anchor_) / window_step * window_step;
    const bool hit = valid_ && !backwards && start >= anchor_ && start < end_ &&
                     start + count <= std::max(end_, moved_end);

    u64 data = now;
    if (hit) {
        if (moved_end > end_) {
            // A drive that had stopped at the window's end reads on from now.
            if (position_ == end_) {
                position_time_ = std::max(position_time_, now);
            }
            end_ = moved_end;
        }
        if (start + count > position_) {
            position_time_ += (start + count - position_) * per_sector;
            position_ = start + count;
            data = position_time_;
        }
    } else {
        const u32 from = valid_ ? position_ : 0;
        const u32 distance = start > from ? start - from : from - start;
        anchor_ = start & ~(block_sectors - 1);
        end_ = anchor_ + window_sectors;
        // After a seek the window fills as it arrives. A read longer than the window waits for
        // the rest at the disc's rate.
        position_ = end_;
        position_time_ = now + cycles(seek_ms(distance));
        if (start + count > end_) {
            position_time_ += (start + count - end_) * per_sector;
            position_ = end_ = start + count;
        }
        data = position_time_;
        valid_ = true;
    }

    last_start_ = start;
    last_count_ = count;
    return std::max(now + cycles(command_ms), data) + cycles(transfer_ms_per_sector * count);
}
