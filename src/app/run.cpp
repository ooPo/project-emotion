#include "app/run.h"

#include "app/output.h"
#include "app/stats.h"
#include "common/log.h"
#include "common/usage.h"
#include "host/audio.h"
#include "host/window.h"
#include "machine/ps2.h"

#include <SDL3/SDL_timer.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <format>
#include <fstream>
#include <limits>
#include <optional>
#include <print>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

// One field, which is how often a window shows a new frame.
constexpr Tick ticks_per_field = 262 * Gs::ticks_per_line;
constexpr u64 milliseconds_per_field = 17;

constexpr u64 progress_interval = 1'000'000'000;
constexpr u64 press_cycles = 300'000'000;

// Keys for a keyboard in the shape of a controller. SDL reports upper-case key names.
std::optional<Pad::Button> button_for_key(std::string_view key) {
    constexpr std::array<std::pair<std::string_view, Pad::Button>, 16> keys = {{
        {"Up", Pad::Button::Up},
        {"Down", Pad::Button::Down},
        {"Left", Pad::Button::Left},
        {"Right", Pad::Button::Right},
        {"X", Pad::Button::Cross},
        {"Z", Pad::Button::Circle},
        {"A", Pad::Button::Square},
        {"S", Pad::Button::Triangle},
        {"Return", Pad::Button::Start},
        {"Backspace", Pad::Button::Select},
        {"Q", Pad::Button::L1},
        {"W", Pad::Button::R1},
        {"1", Pad::Button::L2},
        {"2", Pad::Button::R2},
        {"3", Pad::Button::L3},
        {"4", Pad::Button::R3},
    }};

    for (const auto& [text, button] : keys) {
        if (text == key) {
            return button;
        }
    }
    return std::nullopt;
}

// Keys that push the sticks all the way: IJKL for the left, and TFGH for the right.
class StickKeys {
public:
    void update(std::string_view key, bool pressed, Pad& pad) {
        for (std::size_t i = 0; i < keys_.size(); ++i) {
            if (keys_[i] == key) {
                held_[i] = pressed;
                const std::size_t side = i / keys_per_stick * keys_per_stick;
                const auto [x, y] = position(side);
                pad.set_stick(side == 0 ? Pad::Stick::Left : Pad::Stick::Right, x, y);
            }
        }
    }

private:
    static constexpr std::size_t keys_per_stick = 4;
    static constexpr std::array<std::string_view, 8> keys_ = {"J", "L", "I", "K",
                                                              "F", "H", "T", "G"};

    static u8 axis(bool low, bool high) {
        if (low == high) {
            return Pad::stick_centre;
        }
        return low ? u8{0} : u8{255};
    }

    std::pair<u8, u8> position(std::size_t side) const {
        return {axis(held_[side], held_[side + 1]), axis(held_[side + 2], held_[side + 3])};
    }

    std::array<bool, 8> held_{};
};

// Runs to `target`, stopping to save the machine if that falls on the way.
class Runner {
public:
    Runner(Ps2& ps2, const Options& options, Watch& watch)
        : ps2_{ps2}, watch_{watch}, milestone_path_{options.milestone_path},
          milestone_after_{options.milestone_after * ticks_per_ee_cycle},
          save_path_{options.save_state_path},
          save_at_{options.save_state_cycle * ticks_per_ee_cycle},
          subject_{options.screenshot_subject},
          interval_{options.screenshot_interval * ticks_per_ee_cycle},
          frames_folder_{options.frames_folder},
          frames_interval_{options.frames_interval * ticks_per_ee_cycle} {
        const Tick now = ps2.machine.latest_time();
        if (interval_ != 0) {
            next_screenshot_ = (now / interval_ + 1) * interval_;
        }
        if (frames_interval_ != 0) {
            std::filesystem::create_directories(frames_folder_);
            next_frame_ = (now / frames_interval_ + 1) * frames_interval_;
        }
    }

    void run_until(Tick target) {
        run_to_milestone(target);
        for (;;) {
            const Tick screenshot = interval_ != 0 ? next_screenshot_ : no_stop;
            const Tick frame = frames_interval_ != 0 ? next_frame_ : no_stop;
            const Tick next = std::min(screenshot, frame);
            if (next > target) {
                break;
            }
            run_and_save(next);
            if (next == screenshot) {
                take_screenshot(ps2_.gs.current_frame(), subject_, next);
                next_screenshot_ += interval_;
            }
            if (next == frame) {
                const std::string path =
                    std::format("{}/{:012}.ppm", frames_folder_, next / ticks_per_ee_cycle);
                write_ppm(ps2_.gs.current_frame(), path);
                next_frame_ += frames_interval_;
            }
        }
        run_and_save(target);
    }

private:
    // Runs in hundredths of a second until the milestone's line comes, then to the picture's
    // time, if they're before `target`.
    void run_to_milestone(Tick target);

    // Runs field by field while the --step script waits on something, carrying out each step
    // as its trigger comes. The fields are counted from boot, so a resumed run looks at the same
    // times.
    void run_scripted(Tick target) {
        while ((watch_.script != nullptr && !watch_.script->finished()) || watch_.picture) {
            const Tick now = ps2_.machine.latest_time();
            const Tick field_end = (now / ticks_per_field + 1) * ticks_per_field;
            if (field_end > target) {
                break;
            }
            ps2_.machine.run_until(field_end);
            if (watch_.script != nullptr) {
                watch_.script->advance(ps2_, field_end);
            }
            if (watch_.picture) {
                watch_.picture->look(ps2_.gs.current_frame(), field_end);
            }
        }
        ps2_.machine.run_until(target);
    }

    void run_and_save(Tick target) {
        if (!save_path_.empty() && target >= save_at_) {
            run_scripted(save_at_);

            const std::vector<u8> state = ps2_.machine.save_state();
            std::ofstream file{std::filesystem::path{save_path_}, std::ios::binary};

            file.write(reinterpret_cast<const char*>(state.data()),
                       static_cast<std::streamsize>(state.size()));
            std::println(stderr, "saved {} bytes at cycle {}, {}", state.size(),
                         ps2_.machine.latest_time() / ticks_per_ee_cycle,
                         ps2_.machine.saved_portable() ? "for any layout"
                                                       : "for these domains only");
            if (watch_.script != nullptr) {
                watch_.script->save_progress(std::string{save_path_} + ".script");
            }
            save_path_ = {};
        }
        run_scripted(target);
    }

    Ps2& ps2_;
    Watch& watch_;
    std::string_view milestone_path_; // Cleared once the picture is taken
    Tick milestone_after_;
    std::string_view save_path_;
    Tick save_at_;
    std::string_view subject_;
    Tick interval_;
    Tick next_screenshot_ = 0;
    std::string_view frames_folder_;
    Tick frames_interval_;
    Tick next_frame_ = 0;
    static constexpr Tick no_stop = std::numeric_limits<Tick>::max();
};

void Runner::run_to_milestone(Tick target) {
    constexpr Tick slice = 2'949'120 * ticks_per_ee_cycle;
    while (!milestone_path_.empty()) {
        const Tick seen = watch_.milestone_seen;
        if (seen != Watch::no_milestone) {
            const Tick at = std::max(seen + milestone_after_, ps2_.machine.latest_time());
            if (at > target) {
                return;
            }
            run_and_save(at);
            write_ppm(ps2_.gs.current_frame(), milestone_path_);
            std::println(stderr, "milestone at cycle {}, picture at cycle {}",
                         seen / ticks_per_ee_cycle, at / ticks_per_ee_cycle);
            milestone_path_ = {};
            return;
        }
        const Tick now = ps2_.machine.latest_time();
        if (now >= target) {
            return;
        }
        run_and_save(std::min(target, (now / slice + 1) * slice));
    }
}

} // namespace

// Holds and releases buttons at fixed cycles, so that a boot without a window can get past menus.
void schedule_presses(Ps2& ps2, const Options& options) {
    for (const ScriptedStick& move : options.sticks) {
        Scheduler& scheduler = ps2.iop_scheduler;
        Pad& pad = ps2.sio2.pad();

        if (move.cycle * ticks_per_ee_cycle < ps2.machine.latest_time()) {
            continue;
        }

        scheduler.schedule(move.cycle * ticks_per_ee_cycle,
                           [&pad, move] { pad.set_stick(move.stick, move.x, move.y); });
        scheduler.schedule((move.cycle + move.duration) * ticks_per_ee_cycle, [&pad, move] {
            pad.set_stick(move.stick, Pad::stick_centre, Pad::stick_centre);
        });
    }

    for (const ScriptedPress& press : options.presses) {
        Scheduler& scheduler = ps2.iop_scheduler;
        Pad& pad = ps2.sio2.pad();
        const Pad::Button button = press.button;

        if (press.cycle * ticks_per_ee_cycle < ps2.machine.latest_time()) {
            continue; // It falls before a loaded state.
        }

        scheduler.schedule(press.cycle * ticks_per_ee_cycle,
                           [&pad, button] { pad.set_button(button, true); });
        scheduler.schedule((press.cycle + press_cycles) * ticks_per_ee_cycle,
                           [&pad, button] { pad.set_button(button, false); });
    }
}

int run(Ps2& ps2, const Options& options, Watch& watch) {
    const u64 cycles = options.cycles;
    int status = 0;
    // A console line's guest time. A line comes from the EE's domain or the IOP's, on its
    // thread, so that domain's time is the line's. The EE's console is a device, which brings
    // its time up to date; the IOP's is caught from inside a run, so it needs the exact time.
    Scheduler& ee_scheduler = ps2.machine.scheduler(0);
    const Iop& iop = ps2.iop;
    const auto line_time = [&ee_scheduler, &iop](std::string_view tag) {
        return tag == "console" ? ee_scheduler.now() : iop.exact_time();
    };
    if (!options.stop_on.empty() || !options.milestone.empty() || watch.script != nullptr) {
        logging::set_sink([&watch, line_time](logging::Level level, std::string_view tag,
                                              std::string_view message) {
            logging::write_to_stderr(level, tag, message);
            watch.console(tag, message, [&] { return line_time(tag); });
        });
    }
    const Tick started_at = ps2.machine.latest_time();
    const auto run_started = std::chrono::steady_clock::now();
    if (options.stats) {
        ps2.machine.time_host();
        ps2.gs.count_pictures();
        // Each console line with the guest time it came at, such as when a disc's program
        // loaded.
        logging::set_sink([&watch, line_time](logging::Level level, std::string_view tag,
                                              std::string_view message) {
            logging::write_to_stderr(level, tag, message);
            watch.console(tag, message, [&] { return line_time(tag); });
            if (tag == "console" || tag == "iop console") {
                std::println("stats: {} at {} cycles: {}", tag, line_time(tag) / ticks_per_ee_cycle,
                             message);
                std::fflush(stdout); // Whole, among stderr's lines in the same log
            }
        });
    }
    Runner runner{ps2, options, watch};
    std::vector<s16> recorded;

    const auto record = [&](s16 left, s16 right) {
        if (!options.audio_dump_path.empty()) {
            recorded.push_back(left);
            recorded.push_back(right);
        }
    };

    ps2.spu2.on_sample = record;

    try {
        if (options.window) {
            auto window = HostWindow::open("ps2emu");
            if (!window) {
                std::println(stderr, "{}", window.error());
                return 1;
            }

            // Declared after the window, because closing the window shuts SDL down.
            std::optional<HostAudio> audio;

            if (auto opened = HostAudio::open(Spu2::sample_rate)) {
                audio.emplace(std::move(*opened));
                ps2.spu2.on_sample = [&](s16 left, s16 right) {
                    record(left, right);
                    audio->play(left, right);
                };
            } else {
                std::println(stderr, "no sound: {}", opened.error());
            }

            const Tick limit = cycles * ticks_per_ee_cycle;

            StickKeys stick_keys;

            const auto on_key = [&ps2, &stick_keys](std::string_view key, bool pressed) {
                if (const auto button = button_for_key(key)) {
                    ps2.sio2.pad().set_button(*button, pressed);
                }
                stick_keys.update(key, pressed, ps2.sio2.pad());
            };

            const Tick first = ps2.machine.latest_time() + ticks_per_field;

            for (Tick now = first; now <= limit && window->poll_events(on_key);
                 now += ticks_per_field) {
                const u64 started = SDL_GetTicks();

                runner.run_until(now);
                window->present(ps2.gs.current_frame());

                const u64 spent = SDL_GetTicks() - started;
                if (spent < milliseconds_per_field) {
                    SDL_Delay(static_cast<Uint32>(milliseconds_per_field - spent));
                }
            }
            ps2.spu2.on_sample = {};
        } else if (options.progress) {
            for (u64 done = progress_interval; done < cycles; done += progress_interval) {
                runner.run_until(done * ticks_per_ee_cycle);
                const GsFrame frame = ps2.gs.current_frame();
                std::println(stderr, "{} cycles: ee {:#010x} iop {:#010x} frame {:#018x}", done,
                             ps2.ee.state().pc, ps2.iop.state().pc,
                             frame.width != 0 ? hash_frame(frame) : 0);
            }
            runner.run_until(cycles * ticks_per_ee_cycle);
        } else if (!options.stop_on.empty()) {
            // In slices of a hundredth of a second, stopping after the one the line came in.
            constexpr u64 slice = 2'949'120;
            const Tick limit = cycles * ticks_per_ee_cycle;
            Tick at = ps2.machine.latest_time();
            while (at < limit && !watch.stop_seen) {
                at = std::min<Tick>(limit, (at / ticks_per_ee_cycle + slice) * ticks_per_ee_cycle);
                runner.run_until(at);
            }
            if (watch.stop_seen) {
                std::println(stderr, "stopped on \"{}\" at cycle {}", options.stop_on,
                             ps2.machine.latest_time() / ticks_per_ee_cycle);
            }
        } else {
            runner.run_until(cycles * ticks_per_ee_cycle);
        }
    } catch (const std::exception& error) {
        std::println(stderr, "stopped: {}", error.what());
        status = 1;
    }

    if (options.stats) {
        print_stats(ps2, ps2.machine.latest_time() - started_at,
                    std::chrono::steady_clock::now() - run_started);
    }
    // A step that never came is where a recipe broke, so it's said whatever else is printed.
    if (watch.script != nullptr) {
        if (const auto waiting = watch.script->waiting()) {
            std::println("script: step {} still waiting: {}", waiting->first, waiting->second);
        }
    }

    ps2.spu2.on_sample = {};
    if (!options.audio_dump_path.empty()) {
        write_wav(recorded, options.audio_dump_path);
    }

    const auto keep = [](MemoryCard& card, std::string_view path) {
        if (path.empty()) {
            return;
        }
        const auto image = card.image();
        std::ofstream file{std::filesystem::path{path}, std::ios::binary};
        file.write(reinterpret_cast<const char*>(image.data()),
                   static_cast<std::streamsize>(image.size()));
    };
    keep(ps2.sio2.memory_card(), options.memory_card_path);
    keep(ps2.sio2.second_memory_card(), options.second_memory_card_path);

    if (!options.config_path.empty()) {
        const auto config = ps2.cdvd.config();
        std::ofstream file{std::filesystem::path{options.config_path}, std::ios::binary};
        file.write(reinterpret_cast<const char*>(config.data()),
                   static_cast<std::streamsize>(config.size()));
    }

    print_state(ps2.ee.state());
    std::println("iop pc {:#010x}", ps2.iop.state().pc);

    const GsFrame frame = ps2.gs.current_frame();
    if (frame.width != 0) {
        std::println("frame {}x{} hash {:#018x}", frame.width, frame.height, hash_frame(frame));
    }
    if (!options.dump_path.empty()) {
        write_ppm(frame, options.dump_path);
    }
    if (!options.ram_dump_path.empty()) {
        write_ram(ps2, options.ram_dump_path);
    }
    if (!options.usage_path.empty() && !usage::save(options.usage_path)) {
        std::println(stderr, "can't write {}", options.usage_path);
    }
    logging::set_sink({}); // It refers to the machine, which goes with the caller
    watch.script = nullptr;
    return status;
}
