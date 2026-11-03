#pragma once

#include "common/state_archive.h"
#include "common/types.h"

#include <array>
#include <atomic>
#include <chrono>
#include <exception>
#include <functional>
#include <memory>
#include <thread>
#include <vector>

class Process;
class Scheduler;

// Keeps several domains in step. Each domain is a scheduler on a host thread of its own, and they
// all run to the same boundary, one window at a time, then meet. Everything that crosses domains
// happens there, with every domain paused, in a fixed order: channel contents, then posted
// messages, then accesses that had to wait. An access that waits is the last thing its process
// did in the window, so what it sent before arrives first. A run depends only on guest state,
// however the threads happen to be timed.
class Clock {
public:
    explicit Clock(Tick window);
    ~Clock();

    Clock(const Clock&) = delete;
    Clock& operator=(const Clock&) = delete;

    // The first domain runs on the thread that calls run_until().
    void add_domain(Scheduler& scheduler);
    std::size_t domains() const { return domains_.size(); }
    Tick window() const { return window_; }
    Tick time() const { return time_; }
    void set_time(Tick time) { time_ = time; }

    // Host time spent so far, for seeing where it goes: running each domain, and meeting. The
    // rest of each domain's thread is waiting for the others. Read it between runs.
    struct HostTime {
        std::vector<std::chrono::nanoseconds> running;
        std::chrono::nanoseconds meeting{};
    };
    HostTime host_time() const;

    void run_until(Tick target);

    // A message between domains is a handler, registered while the machine is built, and up to
    // four 32-bit arguments: plain data, so that messages still in flight can be saved.
    using Arguments = std::array<u32, 4>;
    using Handler = std::function<void(const Arguments&)>;
    u32 add_handler(Handler handler);

    // From a domain's own thread: the handler runs at the next boundary, in the time of `to`.
    void post(Scheduler& from, Scheduler& to, u32 handler, const Arguments& arguments);

    // The messages still waiting for a boundary.
    void serialize(StateArchive& archive);

    // From a process: it stops until the next boundary, where `action` runs with every domain
    // paused, and then it carries on from the boundary's time.
    void stall_until_boundary(Scheduler& from, std::function<void()> action);

    // Runs at every boundary, before posts and stalls, in the order added. Cross-domain channels
    // move their contents here.
    void on_boundary(std::function<void(Tick)> transfer) {
        transfers_.push_back(std::move(transfer));
    }

    // Runs last at every boundary, once posted calls have run, such as to take a view of one
    // domain for others to read in the next window.
    void after_boundary(std::function<void()> work) { endings_.push_back(std::move(work)); }

    // Runs the after_boundary() work, such as after loading a state.
    void finish_boundary();

private:
    struct Stall {
        Process* process;
        std::function<void()> action;
    };

    struct Post {
        u32 to; // A domain
        u32 handler;
        Arguments arguments;
    };

    struct Domain {
        Scheduler* scheduler;
        std::vector<Stall> stalls;
        std::vector<Post> posts;
        std::exception_ptr failure;
        std::chrono::nanoseconds running{}; // Written only by the domain's own thread
    };

    void start_threads();
    void run_domain(Domain& domain, Tick boundary);
    void work(std::size_t index);
    void meet(Tick boundary);
    Domain& domain_of(Scheduler& scheduler);

    Tick window_;
    Tick time_ = 0;
    std::vector<std::unique_ptr<Domain>> domains_;
    std::vector<std::function<void(Tick)>> transfers_;
    std::vector<std::function<void()>> endings_;
    std::vector<Handler> handlers_;
    std::chrono::nanoseconds meeting_{};

    // Each window, the coordinator publishes a boundary and bumps the round, and each worker
    // runs its domain and counts itself done.
    std::atomic<u64> round_{0};
    std::atomic<u32> running_{0};
    Tick boundary_ = 0;
    bool stopping_ = false;
    std::vector<std::thread> threads_;
};
