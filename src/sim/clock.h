#pragma once

#include "common/host_time.h"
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
#include <span>
#include <string>
#include <thread>
#include <vector>

class Scheduler;

// Keeps several domains in step, each a scheduler, on as many host threads as it's given. The
// first domain leads, and the rest follow it. There are no boundaries: each domain publishes how
// far it has run, and runs on as far as is safe.
//
// - A follower runs no further than the leader has. Whatever the leader sends it is there before
//   its time comes.
// - Every domain runs no further than each follower plus the latency of its messages, which is
//   the lookahead unless set otherwise. So it has them all before their time.
//
// Everything that crosses domains is a message with a time: its sender's time, plus the latency
// from sender to receiver, none from the leader. A domain runs in segments up to each message's
// time, and takes messages in between: after every event before their time, before any at it,
// ordered by sender and then the order sent. Where those segments fall doesn't matter, since
// nothing depends on where a run stops. The leader reads a follower's state by waiting until the
// follower stands exactly at the leader's time. So what a domain sees depends only on guest time,
// never on how the host's threads happen to run. See docs/architecture.md.
class Clock {
public:
    explicit Clock(Tick lookahead);
    ~Clock();

    Clock(const Clock&) = delete;
    Clock& operator=(const Clock&) = delete;

    // The first domain leads, and runs on the thread that calls run_until().
    void add_domain(Scheduler& scheduler);

    // How many threads run the followers, besides the leader's, which steps them itself when it
    // has to: none runs everything on the leader's thread. Which thread runs a domain changes
    // only how fast the machine goes. By default, each follower has a thread of its own. Set it
    // before the first run.
    void set_threads(std::size_t threads);

    // How long messages from a follower take to reach another domain, instead of the lookahead.
    // A short one keeps the receiver close behind the sender, so it suits a pair where only one
    // speaks to the other, as the GIF does to the GS. Set it before the first run.
    void set_latency(Scheduler& from, Scheduler& to, Tick latency);
    std::size_t domains() const { return domains_.size(); }

    // Whether a follower can send the leader anything before the leader next changes it, as a GS
    // can't with every interrupt masked. A quiet follower doesn't hold the leader back, however
    // far behind it falls. Only the leader changes it, from its own thread, while the follower
    // can't move: through synchronize(), standing at the leader's time, or between runs.
    void set_quiet(Scheduler& follower, bool quiet);
    // The same promise made by rule and not by what the follower can do, for the realtime
    // machine's overlap (docs/overlap.md): if it sends the leader something after all, that
    // arrives late, at the leader's time when it's taken in, and is counted.
    void set_quiet_by_rule(Scheduler& follower, bool quiet);
    u64 late_messages(Scheduler& follower);
    // How many times a follower has sent the leader anything, for whoever would know what a
    // stretch of its work sent.
    u64 sent_to_leader(Scheduler& follower);

    // A narrower promise, for a follower that can only send the leader something because of
    // what another follower, `cause`, sends it: a GS whose one unmasked interrupt is raised by a
    // register written through the GIF. It says when the last such thing was sent
    // (`last_cause`, by `cause`'s clock, written by `cause` as it sends) and until when it may
    // still act on what it has had (`settled_after`, written by the follower before it
    // publishes the time it handled it at). Past both, it can send nothing until `cause` sends
    // it more, so it holds the leader back no more than `cause` does, however far behind it is
    // with the rest of its work. Given once, before the first run; switched as set_quiet() is.
    void quiet_but_for(Scheduler& follower, Scheduler& cause, const std::atomic<Tick>& last_cause,
                       const std::atomic<Tick>& settled_after);
    void set_quiet_but_for_cause(Scheduler& follower, bool quiet);

    // How far the leader may run past where it's safe to stop, to finish what it's doing, such as
    // a compiled block of the EE's whose cost would change if it were cut. It's kept that much
    // further from its followers, so that it still has their messages before their time. At most
    // half the lookahead. Set it before the first run.
    void set_leader_pass(Tick pass) { leader_pass_ = std::min(pass, lookahead_ / 2); }

    // Cuts every domain's steps short at random points, from `seed`, where they'd stop anyway on
    // a host whose threads ran otherwise. Nothing may change but the speed: check-system holds
    // such runs to plain ones, so that nothing comes to depend on where a run stops.
    void cut_steps(u64 seed);
    Tick lookahead() const { return lookahead_; }
    // Messages and stream items sent and not yet delivered, anywhere, taking in what was handed
    // over as a save does. Between runs only.
    std::size_t in_flight();

    // Where the last run_until() left every domain.
    Tick time() const { return time_; }
    void set_time(Tick time);

    // Where host time and messages have gone so far. Read it between runs.
    struct Stats {
        std::vector<std::chrono::nanoseconds> running; // Each domain's steps, on any thread
        std::vector<u64> messages;                     // Messages and stream items each sent

        // The leader's waits: held back because a follower was too far behind, counted by the
        // follower furthest behind, and for reads, by the domain read. Held time includes
        // stepping followers itself.
        std::chrono::nanoseconds held{};
        std::vector<u64> held_by;
        std::chrono::nanoseconds reading{};
        std::vector<u64> reads;
        std::vector<u64> read_waits; // Reads that had to wait for the domain to catch up

        // A follower's waits on its own thread, by the domain whose time held it back: waited_on
        // [follower][other]. Time spent waiting for the run's target, with nothing to do, counts
        // against the follower itself.
        std::vector<std::vector<std::chrono::nanoseconds>> waited_on;
    };
    Stats stats() const;

    // Keeps the host time in the stats: each step's, wait's, hold's and read's. Reading the host's
    // clock that often costs a little, so it's off unless the stats or a trace will be reported.
    void time_host() { timing_ = true; }

    // Runs every domain to `target`, and returns with all of them there.
    void run_until(Tick target);

    // A message's handler, registered while the machine is built, with up to four 32-bit
    // arguments: plain data, so that messages in flight can be saved.
    using Arguments = std::array<u32, 4>;
    using Handler = std::function<void(const Arguments&)>;
    u32 add_handler(Handler handler);

    // From a domain's own thread: the handler runs in `to`'s domain at the sender's time, plus the
    // latency between them.
    void post(Scheduler& from, Scheduler& to, u32 handler, const Arguments& arguments);
    // The same, by domain, in the order added, as a machine's links and channels know them.
    void post(u32 from, u32 to, u32 handler, const Arguments& arguments);
    // As many posts of the same handler, one after another at the same time, the work of finding
    // the way and the time done once.
    void post_many(u32 from, u32 to, u32 handler, std::span<const Arguments> arguments);

    // A stream between domains: each item sent arrives at the sender's time, plus the latency
    // between them, through `accept`, which returns false if there's no room yet.
    // `accepted`, if given, is called once after each run of items one message delivers, any
    // taken, so that `accept` may leave telling its reader until then.
    u32 add_stream(Scheduler& to, std::function<bool(const u128&)> accept,
                   std::function<void()> accepted = {});
    void send(Scheduler& from, u32 stream, const u128& item);
    void send(u32 from, u32 stream, const u128& item);
    // From the receiver's domain: a stream's reader has taken something, so an item waiting for
    // room can go in now.
    void room(u32 stream);

    // From the leader's thread, while it runs: waits until `to` stands at the leader's time, then
    // runs `action`, with `to` held there. The leader sees `to` exactly as it is at that moment.
    void synchronize(Scheduler& from, Scheduler& to, const std::function<void()>& action);

    // Messages and stream items in flight.
    void serialize(StateArchive& archive);

private:
    struct Domain;

    // One stretch of host time in a trace: a step, a wait, a hold or a read.
    struct TraceEvent {
        char kind; // 's'tep, 'w'ait, 'h'eld, 'r'ead
        u8 other;  // The domain it was bounded by or waited on; target or step limit beyond
        s64 start; // Host nanoseconds since the clock began tracing
        s64 end;
        Tick from; // The domain's guest time before and after
        Tick to;
    };
    static constexpr u8 bounded_by_step = 0xFE;
    static constexpr u8 bounded_by_target = 0xFF;

    void trace(Domain& domain, char kind, u8 other, std::chrono::steady_clock::time_point start,
               Tick from, Tick to);
    void write_trace() const;
    u8 bound_of(const Domain& domain, Tick safe) const;

    bool tracing_ = false;
    bool timing_ = false; // Host time goes into the stats; always while tracing

    // The host's time, while timing, and how long since `started` was taken: read at every step
    // of every domain, so by HostTime, which is cheap. A trace takes the steady clock itself:
    // its times are set beside a profiler's, and HostTime drifts from it by milliseconds in
    // seconds, more than most waits last.
    std::chrono::steady_clock::time_point host_now() const {
        if (tracing_) {
            return std::chrono::steady_clock::now();
        }
        return timing_ ? HostTime::now() : std::chrono::steady_clock::time_point{};
    }
    std::chrono::nanoseconds host_since(std::chrono::steady_clock::time_point started) const {
        return host_now() - started;
    }
    std::string trace_path_;
    std::chrono::steady_clock::time_point trace_epoch_;

    // Stream items sent one after another, to the same stream at the same time, travel as one
    // message, which holds their count, and so do calls of the same handler; the items and the
    // calls' arguments go in order beside the messages, by sender. Each still has a sequence
    // number of its own, so a message saved as one per item or call, as SavedMessage, is just
    // what sending them singly would have made.
    struct Message {
        Tick time;
        u32 sender;
        u64 sequence; // Of its first item or call
        u32 target;   // A handler, or a stream
        u32 is_stream;
        u32 count; // Items or calls, each delivered in turn
    };
    struct SavedMessage {
        Tick time;
        u32 sender;
        u64 sequence;
        u32 target;
        u32 is_stream;
        Arguments arguments;
        u128 item;
    };

    // Items and calls' arguments from one sender, in the order sent, taken from the front as
    // they're delivered.
    struct ItemQueue {
        std::vector<u128> items;
        std::size_t head = 0;

        void pop(std::size_t count) {
            head += count;
            if (head == items.size()) {
                items.clear();
                head = 0;
            }
        }

        const u128& front() const { return items[head]; }
        void pop() {
            if (++head == items.size()) {
                items.clear();
                head = 0;
            }
        }
        void append(std::vector<u128>& more) {
            if (head > 0 && head * 2 >= items.size()) {
                items.erase(items.begin(), items.begin() + static_cast<std::ptrdiff_t>(head));
                head = 0;
            }
            items.insert(items.end(), more.begin(), more.end());
            more.clear();
        }
    };

    struct Domain {
        Scheduler* scheduler;
        u32 index;
        std::atomic<Tick> time{0};              // How far it has run, published to the others
        std::atomic<bool> stepping{false};      // Claimed by whichever thread runs it next
        std::atomic<bool> quiet{false};         // Sends the leader nothing; see set_quiet()
        std::atomic<bool> quiet_by_rule{false}; // And if it does, it's late: set_quiet_by_rule()
        mutable std::atomic<u64> late{0};
        mutable std::atomic<u64> to_leader{0};
        // Sends the leader nothing but for what `cause` sends it; see quiet_but_for().
        std::atomic<bool> quiet_but_for_cause{false};
        u32 cause = 0;
        const std::atomic<Tick>* last_cause = nullptr;
        const std::atomic<Tick>* settled_after = nullptr;
        u64 cut_state = 0; // Where the next cut_steps() cut falls, or none

        // What it has sent each domain since it last published, which no domain can need until
        // it publishes a time past them, so they go over then, a batch at a time.
        std::vector<std::vector<Message>> outgoing;
        std::vector<std::vector<u128>> outgoing_items; // Their items and arguments, by receiver

        std::mutex arrivals_lock;
        std::atomic<bool> has_arrivals{false};        // So that taking none needs no lock
        std::vector<Message> arrivals;                // Batches handed over, not yet taken in
        std::vector<Message> taking;                  // Where arrivals go to be taken, keeping room
        std::vector<Message> pending;                 // Taken in, waiting for their time, in order
        std::vector<std::vector<u128>> arrival_items; // Items and arguments handed over, by sender
        std::vector<std::vector<u128>> taking_items;
        std::vector<ItemQueue> pending_items; // Items and arguments taken in, by sender
        std::size_t delivered = 0;            // How many at the front of pending are done
        Tick held_until = 0;                  // A stream item found no room, and tries again then
        u64 sent = 0;

        std::exception_ptr failure;
        std::chrono::nanoseconds running{}; // Written only by whichever thread steps it
        u64 messages = 0;                   // The same

        // Kept by the domain's own follower thread: how long it waited, by the domain that held
        // it back. A wait can end after the run that began it has, while stats() reads, so both
        // hold waits_lock_.
        std::vector<std::chrono::nanoseconds> waited_on;

        // With tracing on, what it did and when: its steps, kept by whichever thread steps it,
        // which is only ever one at a time, and its waits, kept by its own thread.
        std::vector<TraceEvent> trace_steps;
        std::vector<TraceEvent> trace_waits;

        // Kept by the leader's thread, about this domain.
        u64 held_by = 0;
        u64 reads = 0;
        u64 read_waits = 0;
    };

    Domain& domain_of(const Scheduler& scheduler);
    Tick latency(u32 from, u32 to) const;
    Tick bound(const Domain& from, const Domain& to) const;
    void check_route(const Domain& sender, u32 receiver) const;
    void arrive(Domain& from, const Domain& to, const Message& message);

public:
    // A way for a stream to take a run of items at once, as many as it has room for, in place
    // of its accept for each. Before the first run.
    void set_stream_run(u32 stream, std::function<std::size_t(std::span<const u128>)> accept_run);
    // A run of items to one stream at one time, as send() of each in turn.
    void send_run(u32 from, u32 stream, std::span<const u128> items);

private:
    void hand_over(Domain& from);
    void compact(Domain& domain, bool always);
    Tick safe_time(const Domain& domain) const;
    void step(Domain& domain, Tick safe);
    bool try_step(Domain& domain);
    void rethrow_failure(const Domain& domain) const;
    void take_arrivals(Domain& domain);
    Tick next_delivery(const Domain& domain) const;
    void deliver(Domain& domain, Tick now);
    void publish(Domain& domain, Tick time);
    void wait_for_progress(u64 seen);
    void work(std::size_t thread, std::size_t count);
    void start_threads();
    bool step_followers();

    Tick lookahead_;
    Tick leader_pass_ = 0;
    std::vector<Tick> latency_; // By sender, then receiver
    Tick time_ = 0;
    std::vector<std::unique_ptr<Domain>> domains_;
    std::vector<Handler> handlers_;
    std::vector<std::function<bool(const u128&)>> streams_;
    std::vector<std::function<void()>> streams_accepted_;
    std::vector<std::function<std::size_t(std::span<const u128>)>> streams_run_;
    std::vector<u32> stream_domains_; // Each stream's reader's domain

    // Every publish and every new target bumps progress, which waiting threads watch.
    std::atomic<Tick> target_{0};
    std::atomic<u64> progress_{0};
    std::atomic<bool> stopping_{false};
    std::vector<std::thread> threads_;
    std::optional<std::size_t> thread_count_; // Threads for followers, or one each
    std::chrono::nanoseconds held_{};         // The leader's, kept by its thread
    std::chrono::nanoseconds reading_{};
    mutable std::mutex waits_lock_; // For every domain's waited_on
    bool started_ = false;
};
