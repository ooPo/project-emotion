#include "app/watch.h"

#include "common/log.h"
#include "iop/disc_boot.h"
#include "iop/disc_image.h"
#include "machine/ps2.h"

#include <algorithm>
#include <cstdio>
#include <iterator>
#include <memory>
#include <print>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace {

// Finds which of a disc's files a sector read belongs to.
class DiscReads {
public:
    DiscReads(std::vector<DiscFile> files, const Scheduler& scheduler, FileRead file_read)
        : files_{std::move(files)}, read_(files_.size()), scheduler_{scheduler},
          file_read_{std::move(file_read)} {
        std::ranges::sort(files_, {}, &DiscFile::first);
    }

    // From now: inserting the disc reads it, to find its program, before the guest does.
    void start() { started_ = true; }

    void read(u32 sector) {
        if (!started_) {
            return;
        }
        const auto after = std::ranges::upper_bound(files_, sector, {}, &DiscFile::first);
        if (after != files_.begin()) {
            const auto file = std::prev(after);
            const auto index = static_cast<std::size_t>(file - files_.begin());
            if (sector - file->first < std::max<u32>(file->sectors, 1)) {
                file_read_(file->path, scheduler_.now(), !read_[index], sector - file->first);
                read_[index] = true;
                return;
            }
        }
        // In no file: a folder, or data a game keeps outside the disc's file system and reads
        // by its place. Told with no name and the sector of the disc.
        file_read_({}, scheduler_.now(), false, sector);
    }

private:
    std::vector<DiscFile> files_;
    std::vector<bool> read_;
    const Scheduler& scheduler_;
    FileRead file_read_;
    bool started_ = false;
};

constexpr u32 max_console_write = 1024;

} // namespace

void PictureLog::look(const GsFrame& frame, Tick now) {
    watch.look(frame, now);
    const bool now_still = watch.still_since() < now;
    if (now_still != still) {
        std::println("stats: picture at {} cycles: {}",
                     (now_still ? watch.still_since() : now) / ticks_per_ee_cycle,
                     now_still ? "still" : "moving");
    }
    if (watch.changed()) {
        std::println("stats: picture at {} cycles: change", now / ticks_per_ee_cycle);
    }
    still = now_still;
}

void Watch::milestone(std::string_view text, const std::function<Tick()>& time) {
    if (!options.milestone.empty() && milestone_seen == no_milestone &&
        text.find(options.milestone) != std::string_view::npos) {
        milestone_seen = time();
    }
}

void Watch::console(std::string_view tag, std::string_view message,
                    const std::function<Tick()>& time) {
    if (tag != "console" && tag != "iop console") {
        return;
    }
    if (script != nullptr) {
        script->heard_line(message, time());
    }
    if (!options.stop_on.empty() && message.find(options.stop_on) != std::string_view::npos) {
        stop_seen = true;
    }
    milestone(message, time);
}

FileRead Watch::disc_reads() {
    if (!options.stats && !options.watch_disc && options.milestone.empty() && script == nullptr) {
        return {};
    }
    return [this, last_path = std::string{}, next = u32{0}](std::string_view path, Tick time,
                                                            bool first, u32 sector) mutable {
        if (script != nullptr && !path.empty()) {
            script->heard_read(path, time);
        }
        // A run of sectors read one after the other is one line, at its first: where a game
        // goes on its disc, and when, without a line for every sector of a film.
        if (options.watch_disc && (path != last_path || sector != next)) {
            std::println("stats: read at {} cycles: {} +{}", time / ticks_per_ee_cycle,
                         path.empty() ? "(no file)" : path, sector);
            std::fflush(stdout);
            last_path = path;
        }
        next = sector + 1;
        if (!first) {
            return;
        }
        if (options.stats) {
            std::println("stats: disc at {} cycles: {}", time / ticks_per_ee_cycle, path);
            std::fflush(stdout); // Whole, among stderr's lines in the same log
        }
        milestone(path, [time] { return time; });
    };
}

bool insert_disc(Ps2& ps2, const std::filesystem::path& path, FileRead file_read) {
    auto opened = DiscImage::open(path);
    if (!opened) {
        std::println(stderr, "{}", opened.error());
        return false;
    }
    auto image = std::make_shared<const DiscImage>(std::move(*opened));
    std::shared_ptr<DiscReads> reads;
    if (file_read) {
        // The drive is the IOP's, so its domain's time is a read's.
        const Scheduler& scheduler = ps2.machine.scheduler(ps2.machine.domains() > 1 ? 1 : 0);
        reads = std::make_shared<DiscReads>(
            list_disc_files([&image](u32 sector, std::span<u8> out) { image->read(sector, out); }),
            scheduler, std::move(file_read));
    }
    ps2.cdvd.insert_disc(
        image->dvd() ? Cdvd::DiscType::Ps2Dvd : Cdvd::DiscType::Ps2Cd,
        [image, reads](u32 sector, std::span<u8> out) {
            if (reads) {
                reads->read(sector);
            }
            image->read(sector, out);
        },
        image->layout(),
        [image, reads](u32 sector, std::span<u8> out) {
            if (reads) {
                reads->read(sector);
            }
            image->read_raw(sector, out);
        });
    if (reads) {
        reads->start();
    }
    return true;
}

namespace {

class IopConsolePort : public IoDevice {
public:
    static constexpr u32 page = 0x1F802000;
    static constexpr u32 data = 0x1F802023;

    u128 read(u32 /*address*/, unsigned /*bytes*/) override { return {}; }

    void write(u32 address, unsigned /*bytes*/, u128 value) override {
        if (address != data) {
            return;
        }
        const char c = static_cast<char>(value.bytes[0]);
        if (c == '\n') {
            logging::info("iop console", "{}", line_);
            line_.clear();
        } else if (c != '\r') {
            line_.push_back(c);
        }
    }

private:
    std::string line_;
};

} // namespace

std::unique_ptr<IoDevice> add_iop_console_port(Ps2& ps2) {
    auto port = std::make_unique<IopConsolePort>();
    ps2.iop_bus.map_device(IopConsolePort::page, Bus::page_size, *port);
    return port;
}

void capture_iop_console(Ps2& ps2, bool takes_writes) {
    constexpr u32 console_write = 0x12C48; // The BIOS's tty driver's write(fd, data, size)
    ps2.iop.watch({console_write, 0x1420C, 0x1430C},
                  [&ps2, takes_writes, line = std::string{}](IopState& state) mutable {
                      // Other code can land at these addresses once modules move around.
                      if (state.gpr[6] > max_console_write) {
                          return;
                      }
                      for (u32 i = 0; i < state.gpr[6]; ++i) {
                          const char c = static_cast<char>(ps2.iop_bus.read<u8>(state.gpr[5] + i));
                          if (c == '\r') {
                              continue;
                          }
                          if (c != '\n') {
                              line.push_back(c);
                              continue;
                          }
                          logging::info("iop console", "{}", line);
                          line.clear();
                      }
                      // The BIOS's driver reports nothing written, and its file service then
                      // drops the rest of a write that doesn't start on a 16-byte boundary,
                      // having sent the bytes before the boundary first. A console that takes
                      // its writes, as ps2link's does on a PS2, returns the size instead.
                      if (takes_writes && (state.pc & 0x1FFFFFFF) == console_write) {
                          state.gpr[2] = state.gpr[6];
                          state.jump_to(state.gpr[31]);
                      }
                  });
}
