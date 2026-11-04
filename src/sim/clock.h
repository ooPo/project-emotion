#pragma once

#include "common/state_archive.h"
#include "common/types.h"
#include "sim/scheduler.h"

#include <array>
#include <atomic>
#include <chrono>
#include <deque>
#include <exception>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

class Scheduler;

// Keeps several domains in step, each a scheduler on a host thread of its own. The first domain
// leads, and the rest follow it. There are no boundaries: each domain publishes how far it has
// run, and runs on as far as is safe.
//
// - A follower runs no further than the leader has. Whatever the leader sends it is there before
//   its time comes.
// - The leader runs no further than the slowest follower plus the lookahead. A follower's
//   messages take the lookahead to arrive, so the leader has them before their time.
//
// Everything that crosses domains is a message with a time: its sender's time, plus the lookahead
// from a follower. A domain runs in segments up to each message's time, and takes messages in
// between: after every event before their time, before any at it, ordered by sender and then the
// order sent. Where those segments fall doesn't matter, since nothing depends on where a run
// stops. The leader reads a follower's state by waiting until the follower stands
// exactly at the leader's time. So what a domain sees depends only on guest time, never on how
// the host's threads happen to run. See docs/architecture.md.
class Clock {
public:
    explicit Clock(Tick lookahead);
    ~Clock();

    Clock(const Clock&) = delete;
    Clock& operator=(const Clock&) = delete;

    // The first domain leads, and runs on the thread that calls run_until().
    void add_domain(Scheduler& scheduler);
    std::size_t domains() const { return domains_.size(); }
    Tick lookahead() const { return lookahead_; }

    // Where the last run_until() left every domain.
    Tick time() const { return time_; }
    void set_time(Tick time);

    // Host time spent so far running each domain. The rest of each domain's thread is waiting
    // for the others. Read it between runs.
    struct HostTime {
        std::vector<std::chrono::nanoseconds> running;
    };
    HostTime host_time() const;

    // Runs every domain to `target`, and returns with all of them there.
    void run_until(Tick target);

    // A message's handler, registered while the machine is built, with up to four 32-bit
    // arguments: plain data, so that messages in flight can be saved.
    using Arguments = std::array<u32, 4>;
    using Handler = std::function<void(const Arguments&)>;
    u32 add_handler(Handler handler);

    // From a domain's own thread: the handler runs in `to`'s domain at the sender's time, plus the
    // lookahead if a follower sends it.
    void post(Scheduler& from, Scheduler& to, u32 handler, const Arguments& arguments);

    // A stream between domains: each item sent arrives at the sender's time, plus the lookahead
    // from a follower, through `accept`, which returns false if there's no room yet.
    u32 add_stream(Scheduler& to, std::function<bool(const u128&)> accept);
    void send(Scheduler& from, u32 stream, const u128& item);

    // From the leader's thread, while it runs: waits until `to` stands at the leader's time, then
    // runs `action`, with `to` held there. The leader sees `to` exactly as it is at that moment.
    void synchronize(Scheduler& from, Scheduler& to, const std::function<void()>& action);

    // Messages and stream items in flight.
    void serialize(StateArchive& archive);

private:
    struct Message {
        Tick time;
        u32 sender;
        u64 sequence;
        u32 target; // A handler, or a stream
        u32 is_stream;
        Arguments arguments;
        u128 item;
    };

    struct Domain {
        Scheduler* scheduler;
        u32 index;
        std::atomic<Tick> time{0};         // How far it has run, published to the others
        std::atomic<bool> stepping{false}; // Claimed by whichever thread runs it next

        std::mutex arrivals_lock;
        std::atomic<bool> has_arrivals{false}; // So that taking none needs no lock
        std::vector<Message> arrivals;         // Sent here, not yet taken in
        std::deque<Message> pending;           // Taken in, waiting for their time, in order
        Tick held_until = 0;                   // A stream item found no room, and tries again then
        u64 sent = 0;

        std::exception_ptr failure;
        std::chrono::nanoseconds running{}; // Written only by the domain's own thread
    };

    Domain& domain_of(const Scheduler& scheduler);
    Tick latency_from(const Domain& sender) const;
    void arrive(Domain& to, Message message);
    Tick safe_time(const Domain& domain) const;
    void step(Domain& domain, Tick safe);
    bool try_step(Domain& domain);
    void rethrow_failure(const Domain& domain) const;
    void take_arrivals(Domain& domain);
    Tick next_delivery(const Domain& domain) const;
    void deliver(Domain& domain, Tick now);
    void publish(Domain& domain, Tick time);
    void wait_for_progress(u64 seen);
    void work(std::size_t index);
    void start_threads();

    Tick lookahead_;
    Tick time_ = 0;
    std::vector<std::unique_ptr<Domain>> domains_;
    std::vector<Handler> handlers_;
    std::vector<std::function<bool(const u128&)>> streams_;
    std::vector<u32> stream_domains_; // Each stream's reader's domain

    // Every publish and every new target bumps progress, which waiting threads watch.
    std::atomic<Tick> target_{0};
    std::atomic<u64> progress_{0};
    std::atomic<bool> stopping_{false};
    std::vector<std::thread> threads_;
};
