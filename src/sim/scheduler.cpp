#include "sim/scheduler.h"

#include "sim/process.h"

#include <algorithm>
#include <cassert>
#include <format>
#include <limits>
#include <ranges>
#include <string>

namespace {

constexpr Tick never = std::numeric_limits<Tick>::max();

} // namespace

void Scheduler::run_until(Tick target) {
    for (;;) {
        Process* next = nullptr;
        Tick runner_up = never;
        bool any_blocked = false;

        for (Process* process : processes_) {
            if (process->finished()) {
                continue;
            }
            if (process->blocked()) {
                any_blocked = true;
                continue;
            }
            if (next == nullptr || process->now() < next->now()) {
                if (next != nullptr) {
                    runner_up = next->now();
                }
                next = process;
            } else {
                runner_up = std::min(runner_up, process->now());
            }
        }

        const Tick next_event = events_.empty() ? never : events_.begin()->first.time;
        const Tick next_process = next == nullptr ? never : next->now();

        if (next_event < target && next_event <= next_process) {
            fire_next_event();
            continue;
        }

        if (next == nullptr) {
            if (any_blocked && events_.empty()) {
                report_deadlock();
            }
            return;
        }

        if (next->now() >= target) {
            return;
        }

        Tick limit = std::min(target, next_event);
        if (runner_up != never) {
            limit = std::min(limit, runner_up + slice_);
        }

        current_ = next;
        next->run_until(limit);
        current_ = nullptr;
    }
}

void Scheduler::stop() {
    for (Process* process : processes_ | std::views::reverse) {
        process->stop();
    }
}

EventId Scheduler::schedule(Tick time, Event event) {
    const EventId id{time, next_sequence_++};
    events_.emplace(id, std::move(event));
    limit_running(time);
    return id;
}

bool Scheduler::cancel(EventId id) {
    return events_.erase(id) != 0;
}

Tick Scheduler::now() const {
    return current_ != nullptr ? current_->now() : event_time_;
}

Process& Scheduler::current() const {
    assert(current_ != nullptr);
    return *current_;
}

// The running process's limit was set before this change, so a process it has just woken, or an
// event it has just scheduled, could otherwise fall far behind it.
void Scheduler::limit_running(Tick limit) {
    if (current_ != nullptr) {
        current_->deadline_ = std::min(current_->deadline_, limit);
    }
}

void Scheduler::fire_next_event() {
    // Detach the event first, because it may schedule or cancel others.
    auto node = events_.extract(events_.begin());
    event_time_ = node.key().time;
    node.mapped()();
}

void Scheduler::report_deadlock() const {
    std::string report = "deadlock: no process can run and no event is pending";

    for (const Process* process : processes_) {
        report +=
            std::format("\n  {} at tick {}: {}", process->name(), process->now(),
                        process->blocked() ? std::format("blocked on {}", process->blocked_on())
                                           : std::string{"finished"});
    }

    throw Deadlock{report};
}
