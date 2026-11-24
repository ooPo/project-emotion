#pragma once

#include "common/state_archive.h"
#include "common/types.h"

#include <algorithm>
#include <compare>
#include <functional>
#include <stdexcept>
#include <string>
#include <vector>

class Clock;
class Process;

// Thrown when processes are blocked and nothing can ever wake them. The message describes every
// process's state.
class Deadlock : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

// Identifies a scheduled event. Events at the same time fire in the order they were scheduled.
struct EventId {
    Tick time;
    u64 sequence;

    auto operator<=>(const EventId&) const = default;
};

// A kind of event that can be saved: a handler and its name, with one number as its argument.
using EventType = u32;

// Runs the processes of one domain on the calling thread. The process furthest behind always
// runs next, and ties go to the process that was added first, so a run depends only on guest
// state.
class Scheduler {
public:
    using Event = std::move_only_function<void()>;

    // How far a process may run past the next process in time. A larger slice switches less
    // often, but delays what other processes can observe. This value is a starting point to tune.
    static constexpr Tick default_slice = 64 * ticks_per_ee_cycle;

    explicit Scheduler(Tick slice = default_slice) : slice_{slice} {}

    Scheduler(const Scheduler&) = delete;
    Scheduler& operator=(const Scheduler&) = delete;

    // Runs until every runnable process has reached `target`, firing events before that time, and
    // returns where it stopped: `target`, or earlier if an event asked to end the run early. An
    // exception from a process ends the run. Nothing is due for up to `may_pass` after `target`,
    // so a process may run that far past it to finish what it's doing; see
    // Process::cycles_may_pass().
    Tick run_until(Tick target, Tick may_pass = 0);

    // From an event, in a domain without processes: the run ends after it, at its time, so that
    // the clock can deliver something that couldn't wait for the run's end.
    void end_run_early() { end_early_ = true; }
    bool has_processes() const { return !processes_.empty(); }

    // Unwinds every process. Call this while the processes are still alive.
    void stop();

    // Events run on the scheduler's stack, so they must not block.
    EventId schedule(Tick time, Event event);

    // A device's events go through a handler it registers once, in its constructor, because a
    // queue of closures can't be written to a file. Events scheduled as closures aren't saved.
    EventType register_event(std::string name, std::function<void(u32)> handler);
    EventId schedule(Tick time, EventType type, u32 argument = 0);

    bool cancel(EventId id);

    // The time of the running process or event.
    Tick now() const;

    // Counts something that changed the domain outside an event, such as a clock's boundary, so
    // that idle processes look again.
    void note_happening() { ++happenings_; }

    // Counts reads of another domain, which a clock makes while this domain's process waits.
    void note_remote_read(Tick time) {
        ++remote_reads_;
        last_remote_read_ = time;
    }
    u64 remote_reads() const { return remote_reads_; }
    Tick last_remote_read() const { return last_remote_read_; }

    // A state is in two parts, so that one saved with one layout of domains can load into
    // another (Machine::serialize). The portable part names each event's handler and each
    // process, which any layout has somewhere; the native part is this scheduler's own record,
    // which only the same layout can use. Only a new machine can be loaded into.
    struct SavedEvent {
        std::string handler;
        Tick time = 0;
        u64 sequence = 0;
        u32 argument = 0;
        void serialize(StateArchive& archive) { archive(handler, time, sequence, argument); }
    };
    struct SavedProcess {
        std::string name;
        Tick now = 0;
        Tick deadline = 0;
        bool idle = false;
        bool resume_idle = false;
        bool idle_unchanged = false; // Nothing has happened since it went idle
        Tick idle_until = 0;
        void serialize(StateArchive& archive) {
            archive(name, now, deadline, idle, resume_idle, idle_unchanged, idle_until);
        }
    };
    void save_portable(std::vector<SavedEvent>& events, std::vector<SavedProcess>& processes) const;
    // Takes the events whose handlers are its own and the processes that are, and returns how
    // many it took. From another layout, which numbers events its own way, the events are
    // numbered again in order of time, and the scheduler starts at `time` with nothing else
    // carried over.
    std::size_t load_portable(const std::vector<SavedEvent>& events,
                              const std::vector<SavedProcess>& processes, Tick time,
                              bool same_layout);
    void serialize_native(StateArchive& archive);

    // The time of the last event, or of the boundary the run last reached.
    Tick event_time() const { return event_time_; }

    // Whether every process is at a point where it holds nothing on its stack.
    bool all_parked() const;

    // The clock this scheduler is a domain of, if any. In a domain, a blocked process can be woken
    // from outside, so blocking isn't a deadlock.
    Clock* clock() const { return clock_; }
    void join_clock(Clock& clock) { clock_ = &clock; }

    // Called by the clock at a boundary, once this domain has run to it, so that work done there
    // happens at the boundary's time.
    void reach(Tick time) { event_time_ = std::max(event_time_, time); }

    // The furthest time any process has reached.
    Tick latest_time() const;

    // The running process, if there is one. Events run outside any process.
    bool has_current() const { return current_ != nullptr; }
    Process& current() const;

private:
    friend class Process;

    void add(Process& process) { processes_.push_back(&process); }
    void on_wake(Tick time) { limit_running(time + slice_); }
    void limit_running(Tick limit);
    void fire_next_event();
    [[noreturn]] void report_deadlock() const;

    struct EventHandler {
        std::string name;
        std::function<void(u32)> handler;
    };

    // Plain data, so that the few pending move cheaply; a closure waits in `closures_`.
    struct Pending {
        EventId id;
        EventType type = 0;
        u32 argument = 0;
        bool closure = false;
    };
    void insert_event(Pending event);
    Event take_closure(u64 sequence);

    Tick slice_;
    std::vector<Process*> processes_;
    std::vector<EventHandler> handlers_;
    bool end_early_ = false;
    // In order of time, the next first. A domain has only a few pending at once, so a vector
    // searched from its end beats a tree, which allocates for each.
    std::vector<Pending> events_;
    std::vector<std::pair<u64, Event>> closures_; // By sequence, for events scheduled as closures
    u64 next_sequence_ = 0;
    u64 remote_reads_ = 0;
    Tick last_remote_read_ = 0;
    u64 happenings_ = 0; // Events fired, and other changes, so that idle processes know
    Process* current_ = nullptr;

    // A process whose slice a run's target cut short, which carries on first next time, to the
    // same end, so that where runs stop doesn't change which process runs when.
    Process* slice_owner_ = nullptr;
    Tick slice_end_ = 0;
    Clock* clock_ = nullptr;
    Tick event_time_ = 0;
};
