#include "app/stats.h"

#include "app/output.h"
#include "machine/overlap.h"
#include "machine/ps2.h"

#include <array>
#include <print>
#include <string_view>

void print_stats(const Ps2& ps2, Tick guest, std::chrono::nanoseconds wall) {
    const auto seconds = [](std::chrono::nanoseconds time) {
        return std::chrono::duration<double>(time).count();
    };
    const double host = seconds(wall);
    const double cycles = static_cast<double>(guest / ticks_per_ee_cycle);
    const auto share = [host](double part) { return host > 0 ? 100.0 * part / host : 0.0; };

    std::println("stats: {:.0f} cycles in {:.2f} s, {:.1f}% of real speed", cycles, host,
                 100.0 * cycles / ee_cycles_per_second / host);

    const std::size_t domains = ps2.machine.domains();
    constexpr std::array<std::string_view, 4> names = {"EE", "IOP", "graphics", "GS"};
    const std::size_t gs_domain = domains == 4 ? 3 : 0;
    const GsDrawing::HostTime drawing = ps2.gs.drawing_time();
    const auto clock = ps2.machine.clock_stats();

    // What the game itself managed, in guest time: a game that slows down in guest time can
    // look no different above.
    const Gs::Pictures pictures = ps2.gs.pictures();
    const double guest_seconds = cycles / ee_cycles_per_second;
    std::println("stats: guest     {} fields, {} new pictures, {:.1f} pictures per second",
                 pictures.fields, pictures.new_pictures,
                 guest_seconds > 0 ? static_cast<double>(pictures.new_pictures) / guest_seconds
                                   : 0.0);

    for (std::size_t domain = 0; domain < domains; ++domain) {
        const double running = clock ? seconds(clock->running[domain]) : host;
        const std::string_view name = domains == 1 ? "machine" : names[domain];
        std::print("stats: {:<9} running {:6.2f} s {:5.1f}%, waiting {:6.2f} s {:5.1f}%", name,
                   running, share(running), host - running, share(host - running));
        if (domain == gs_domain) {
            std::print(", of its running {:.2f} s waiting for drawing", seconds(drawing.waiting));
        }
        std::println("");
    }

    const double drawn = seconds(drawing.drawing);
    std::println("stats: drawing   {} threads, {:.2f} s of work, {:.1f}% of each thread",
                 drawing.threads, drawn, share(drawn / drawing.threads));
    if (drawing.preparing.count() != 0) {
        std::println("stats: preparing {:.2f} s of work, {:.1f}% of its thread",
                     seconds(drawing.preparing), share(seconds(drawing.preparing)));
    }

    if (clock) {
        // Why the EE's domain waited: held back by a follower too far behind, counted by the one
        // furthest behind, or reading another domain that hadn't caught up.
        std::print("stats: EE held   {:.2f} s, behind", seconds(clock->held));
        for (std::size_t domain = 1; domain < domains; ++domain) {
            std::print(" {} {}", names[domain], clock->held_by[domain]);
        }
        std::println(" times");
        std::print("stats: EE reads  {:.2f} s waiting,", seconds(clock->reading));
        for (std::size_t domain = 1; domain < domains; ++domain) {
            std::print(" {} {} of {}", names[domain], clock->read_waits[domain],
                       clock->reads[domain]);
        }
        std::println("");
        // Why each follower's thread waited: for the domain whose time held it back.
        for (std::size_t domain = 1; domain < domains && domain < clock->waited_on.size();
             ++domain) {
            std::print("stats: {:8} waited", names[domain]);
            for (std::size_t other = 0; other < domains; ++other) {
                std::print(" {} {:.2f} s", other == domain ? "target" : names[other],
                           seconds(clock->waited_on[domain][other]));
            }
            std::println("");
        }
        std::print("stats: messages ");
        for (std::size_t domain = 0; domain < domains; ++domain) {
            std::print(" {} {}", names[domain], clock->messages[domain]);
        }
        std::println(" sent");
    }

    if (ps2.overlap != nullptr) {
        const Overlap::Counts flights = ps2.overlap->counts();
        if (flights.flown != 0) {
            std::println("stats: overlap  {} of {} lists flown, {} landed early; FINISH told {} "
                         "times, {} before the GS's own, {} untold; {} late messages",
                         flights.flown, flights.lists, flights.landed_early, flights.finishes_told,
                         flights.finishes_early, flights.finishes_untold, flights.late);
        }
    }
    for (const auto& [name, count] : ps2.ee.engine().counts()) {
        std::println("stats: EE engine {} {}", count, name);
    }
}
