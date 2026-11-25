#include "sim/scheduler.h"

#include "common/host_float.h"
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

Tick Scheduler::run_until(Tick target, Tick may_pass) {
    // Events and the scheduler's own code run in the standard float mode, whichever thread runs
    // them and whatever mode it was in; each process brings its own.
    const host_float::StandardRounding standard;
    for (;;) {
        if (end_early_) {
            end_early_ = false;
            assert(processes_.empty());
            return std::min(target, now());
        }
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

        // A slice cut short by the last run's target carries on, as if the run hadn't stopped.
        Tick slice_end = never;
        if (slice_owner_ != nullptr) {
            if (!slice_owner_->finished() && !slice_owner_->blocked() &&
                slice_owner_->now() < slice_end_) {
                next = slice_owner_;
                slice_end = slice_end_;
            } else {
                slice_owner_ = nullptr;
            }
        } else if (runner_up != never) {
            slice_end = runner_up + slice_;
        }

        const Tick next_event = events_.empty() ? never : events_.front().id.time;
        const Tick next_process = next == nullptr ? never : next->now();

        if (next_event < target && next_event <= next_process) {
            fire_next_event();
            continue;
        }

        if (next == nullptr) {
            if (any_blocked && events_.empty() && clock_ == nullptr) {
                report_deadlock();
            }
            return target;
        }

        if (next->now() >= target) {
            return target;
        }

        const Tick limit = std::min({target, next_event, slice_end});

        // An idle process with nothing new to see just moves on in time, without running, so
        // that stopping at `target` changes nothing.
        if (next->idle_) {
            if (next->idle_since_ == happenings_ && !next->resume_idle_ &&
                next->now_ < next->idle_until_) {
                const Tick until = std::min(limit, next->idle_until_);
                next->now_ = std::max(next->now_, until);
                if (until == limit && limit < target && limit < next_event) {
                    next->resume_idle_ = true; // Another process's turn, as a run would end
                }
                // Cut short by the target, it carries on first next time, as a busy one does.
                const bool cut_short = until == target && target < slice_end &&
                                       target < next_event && target < next->idle_until_;
                slice_owner_ = cut_short ? next : nullptr;
                slice_end_ = slice_end;
                continue;
            }
            next->idle_ = false;
            next->resume_idle_ = false;
        }

        // Stopped only by the target, it may pass it, as far as the next thing due.
        Tick hard = limit;
        if (limit == target && target < next_event && target < slice_end && may_pass != 0) {
            hard = std::min({target + may_pass, next_event, slice_end});
        }
        current_ = next;
        next->run_until(limit, hard);
        current_ = nullptr;

        // Stopped by the target before its slice ended, it owns the rest of the slice.
        const bool cut_short = target < slice_end && target < next_event && next->now() >= target &&
                               next->now() < slice_end && !next->finished() && !next->blocked() &&
                               !next->idle_;
        if (cut_short) {
            slice_owner_ = next;
            slice_end_ = slice_end;
        } else {
            slice_owner_ = nullptr;
        }
    }
}

void Scheduler::stop() {
    for (Process* process : processes_ | std::views::reverse) {
        process->stop();
    }
}

EventId Scheduler::schedule(Tick time, Event event) {
    const EventId id{time, next_sequence_++};
    closures_.emplace_back(id.sequence, std::move(event));
    insert_event({id, 0, 0, true});
    limit_running(time);
    return id;
}

EventType Scheduler::register_event(std::string name, std::function<void(u32)> handler) {
    handlers_.push_back({std::move(name), std::move(handler)});
    return static_cast<EventType>(handlers_.size() - 1);
}

EventId Scheduler::schedule(Tick time, EventType type, u32 argument) {
    const EventId id{time, next_sequence_++};
    insert_event({id, type, argument});
    limit_running(time);
    return id;
}

// After the last event due no later, as most are the latest yet.
void Scheduler::insert_event(Pending event) {
    auto at = events_.end();
    while (at != events_.begin() && event.id < (at - 1)->id) {
        --at;
    }
    events_.insert(at, event);
}

Scheduler::Event Scheduler::take_closure(u64 sequence) {
    const auto found = std::ranges::find(closures_, sequence, &std::pair<u64, Event>::first);
    Event closure = std::move(found->second);
    closures_.erase(found);
    return closure;
}

bool Scheduler::cancel(EventId id) {
    const auto found = std::ranges::find(events_, id, &Pending::id);
    if (found == events_.end()) {
        return false;
    }
    if (found->closure) {
        take_closure(id.sequence);
    }
    events_.erase(found);
    return true;
}

void Scheduler::save_portable(std::vector<SavedEvent>& events,
                              std::vector<SavedProcess>& processes) const {
    for (const Pending& event : events_) {
        if (!event.closure) {
            events.push_back(
                {handlers_[event.type].name, event.id.time, event.id.sequence, event.argument});
        }
    }
    for (const Process* process : processes_) {
        processes.push_back({process->name_, process->now_, process->deadline_, process->idle_,
                             process->resume_idle_, process->idle_since_ == happenings_,
                             process->idle_until_});
    }
}

std::size_t Scheduler::load_portable(const std::vector<SavedEvent>& events,
                                     const std::vector<SavedProcess>& processes, Tick time,
                                     bool same_layout) {
    std::size_t taken = 0;
    events_.clear();
    closures_.clear();
    std::vector<std::pair<const SavedEvent*, EventType>> mine;
    for (const SavedEvent& event : events) {
        const auto handler = std::ranges::find(handlers_, event.handler, &EventHandler::name);
        if (handler != handlers_.end()) {
            mine.emplace_back(&event, static_cast<EventType>(handler - handlers_.begin()));
        }
    }
    if (!same_layout) {
        std::ranges::stable_sort(mine, {}, [](const auto& item) { return item.first->time; });
    }
    for (std::size_t i = 0; i < mine.size(); ++i) {
        const auto& [event, type] = mine[i];
        const u64 sequence = same_layout ? event->sequence : i;
        insert_event({EventId{event->time, sequence}, type, event->argument});
    }
    taken += mine.size();

    for (const SavedProcess& saved : processes) {
        const auto process = std::ranges::find(processes_, saved.name, &Process::name_);
        if (process == processes_.end()) {
            continue;
        }
        Process& into = **process;
        into.now_ = saved.now;
        into.deadline_ = saved.deadline;
        into.hard_deadline_ = saved.deadline;
        into.idle_ = saved.idle;
        into.resume_idle_ = saved.resume_idle;
        into.idle_since_ = saved.idle_unchanged ? happenings_ : happenings_ - 1;
        into.idle_until_ = saved.idle_until;
        ++taken;
    }

    if (!same_layout) {
        next_sequence_ = mine.size();
        event_time_ = time;
        slice_owner_ = nullptr;
        slice_end_ = 0;
    }
    return taken;
}

void Scheduler::serialize_native(StateArchive& archive) {
    std::vector<std::string> names;
    for (const EventHandler& handler : handlers_) {
        names.push_back(handler.name);
    }
    std::vector<std::string> saved_names = names;
    archive(saved_names);
    if (saved_names != names) {
        throw StateError{"this state's events don't match this build"};
    }

    // The slice's owner, by its place among the processes, or none.
    auto owner = static_cast<u32>(processes_.size());
    for (u32 index = 0; index < processes_.size(); ++index) {
        if (processes_[index] == slice_owner_) {
            owner = index;
        }
    }
    archive(next_sequence_, event_time_, happenings_, owner, slice_end_, remote_reads_,
            last_remote_read_);
    if (archive.loading()) {
        slice_owner_ = owner < processes_.size() ? processes_[owner] : nullptr;
    }
    for (Process* process : processes_) {
        archive(process->idle_since_);
    }
}

bool Scheduler::all_parked() const {
    return std::ranges::all_of(processes_,
                               [](const Process* process) { return process->parked(); });
}

Tick Scheduler::latest_time() const {
    Tick latest = event_time_;
    for (const Process* process : processes_) {
        latest = std::max(latest, process->now());
    }
    return latest;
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
    if (current_ != nullptr && (limit < current_->deadline_ || limit < current_->hard_deadline_)) {
        current_->deadline_ = std::min(current_->deadline_, limit);
        current_->hard_deadline_ = std::min(current_->hard_deadline_, limit);
        current_->limit_lowered();
    }
}

void Scheduler::fire_next_event() {
    // Detach the event first, because it may schedule or cancel others.
    const Pending event = events_.front();
    events_.erase(events_.begin());

    event_time_ = event.id.time;
    ++happenings_;
    if (event.closure) {
        take_closure(event.id.sequence)();
    } else {
        handlers_[event.type].handler(event.argument);
    }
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
