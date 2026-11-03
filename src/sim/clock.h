#pragma once

#include "common/types.h"

#include <atomic>
#include <exception>
#include <functional>
#include <memory>
#include <thread>
#include <vector>

class Process;
class Scheduler;

// Keeps several domains in step. Each domain is a scheduler on a host thread of its own, and they
// all run to the same boundary, one window at a time, then meet. Everything that crosses domains
// happens there, with every domain paused, in a fixed order: accesses that had to wait, then
// channel contents, then posted messages. A run therefore depends only on guest state, however
// the threads happen to be timed.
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

    void run_until(Tick target);

    // From a domain's own thread: `action` runs at the next boundary, in the time of `to`.
    void post(Scheduler& from, Scheduler& to, std::function<void()> action);

    // From a process: it stops until the next boundary, where `action` runs with every domain
    // paused, and then it carries on from the boundary's time.
    void stall_until_boundary(Scheduler& from, std::function<void()> action);

    // Runs at every boundary, after the stalls, in the order added. Cross-domain channels move
    // their contents here.
    void on_boundary(std::function<void(Tick)> transfer) {
        transfers_.push_back(std::move(transfer));
    }

private:
    struct Stall {
        Process* process;
        std::function<void()> action;
    };

    struct Post {
        Scheduler* to;
        std::function<void()> action;
    };

    struct Domain {
        Scheduler* scheduler;
        std::vector<Stall> stalls;
        std::vector<Post> posts;
        std::exception_ptr failure;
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

    // Each window, the coordinator publishes a boundary and bumps the round, and each worker
    // runs its domain and counts itself done.
    std::atomic<u64> round_{0};
    std::atomic<u32> running_{0};
    Tick boundary_ = 0;
    bool stopping_ = false;
    std::vector<std::thread> threads_;
};
