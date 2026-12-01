#include "sim/clock.h"

#include "common/thread_name.h"
#include "sim/det_log.h"
#include "sim/scheduler.h"

#include <algorithm>
#include <bit>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>

namespace {

constexpr Tick never = std::numeric_limits<Tick>::max();

// A stream item that found its reader's FIFO full tries again this much later.
constexpr Tick retry_delay = 8 * ticks_per_ee_cycle;
// A domain without processes waits for its reader to make room, rather than trying again.
constexpr Tick waiting_for_room = std::numeric_limits<Tick>::max() - 1;

// Waiting spins first, since another domain usually moves on within microseconds and waking a
// sleeping thread takes longer than that. A paused machine, such as between frames in a window,
// still goes to sleep.
constexpr int spins_before_sleeping = 1 << 14;

void relax() {
    relax_cpu();
}

bool before(const auto& a, const auto& b) {
    if (a.time != b.time) {
        return a.time < b.time;
    }
    if (a.sender != b.sender) {
        return a.sender < b.sender;
    }
    return a.sequence < b.sequence;
}

} // namespace

Clock::Clock(Tick lookahead) : lookahead_{lookahead} {
    assert(lookahead > 0);
    // PS2EMU_CLOCK_TRACE names a file for a trace of every step and wait, in the Chrome trace
    // format that Perfetto opens.
    if (const char* path = std::getenv("PS2EMU_CLOCK_TRACE")) {
        tracing_ = true;
        timing_ = true;
        trace_path_ = path;
        trace_epoch_ = std::chrono::steady_clock::now();
    }
}

Clock::~Clock() {
    stopping_ = true;
    progress_.fetch_add(1);
    progress_.notify_all();
    for (std::thread& thread : threads_) {
        thread.join();
    }
    if (tracing_) {
        write_trace();
    }
}

void Clock::trace(Domain& domain, char kind, u8 other, std::chrono::steady_clock::time_point start,
                  Tick from, Tick to) {
    const auto since = [this](std::chrono::steady_clock::time_point at) {
        return std::chrono::duration_cast<std::chrono::nanoseconds>(at - trace_epoch_).count();
    };
    (kind == 's' ? domain.trace_steps : domain.trace_waits)
        .push_back({kind, other, since(start), since(std::chrono::steady_clock::now()), from, to});
}

// The domain whose time set `safe` for this one, or the step limit or the run's target.
u8 Clock::bound_of(const Domain& domain, Tick safe) const {
    if (safe >= target_.load(std::memory_order_acquire)) {
        return bounded_by_target;
    }
    for (const auto& other : domains_) {
        if (other.get() != &domain && bound(*other, domain) == safe) {
            return static_cast<u8>(other->index);
        }
    }
    return bounded_by_step;
}

void Clock::write_trace() const {
    std::FILE* file = std::fopen(trace_path_.c_str(), "w");
    if (file == nullptr) {
        return;
    }
    static constexpr const char* names[] = {"EE", "IOP", "graphics", "GS"};
    const auto name_of = [&](u32 index) {
        return index < std::size(names) ? names[index] : "domain";
    };
    std::fprintf(file, "{\"traceEvents\":[\n");
    bool first = true;
    for (const auto& domain : domains_) {
        std::fprintf(file,
                     "%s{\"ph\":\"M\",\"pid\":1,\"tid\":%u,\"name\":\"thread_name\","
                     "\"args\":{\"name\":\"%s\"}}",
                     first ? "" : ",\n", domain->index, name_of(domain->index));
        first = false;
        std::vector<TraceEvent> events = domain->trace_steps;
        events.insert(events.end(), domain->trace_waits.begin(), domain->trace_waits.end());
        for (const TraceEvent& event : events) {
            const char* kind = event.kind == 's'   ? "step"
                               : event.kind == 'w' ? "wait"
                               : event.kind == 'h' ? "held"
                                                   : "read";
            const char* other = event.other == bounded_by_step     ? "step limit"
                                : event.other == bounded_by_target ? "target"
                                                                   : name_of(event.other);
            std::fprintf(file,
                         ",\n{\"ph\":\"X\",\"pid\":1,\"tid\":%u,\"name\":\"%s %s\","
                         "\"ts\":%.3f,\"dur\":%.3f,\"args\":{\"from\":%llu,\"to\":%llu}}",
                         domain->index, kind, other, static_cast<double>(event.start) / 1000.0,
                         static_cast<double>(event.end - event.start) / 1000.0,
                         static_cast<unsigned long long>(event.from / ticks_per_ee_cycle),
                         static_cast<unsigned long long>(event.to / ticks_per_ee_cycle));
        }
    }
    // Where the trace's times start on the host's steady clock, CLOCK_MONOTONIC on Linux, so
    // that samples taken on that clock, such as perf's with -k CLOCK_MONOTONIC, can be placed in
    // it.
    const auto epoch =
        std::chrono::duration_cast<std::chrono::nanoseconds>(trace_epoch_.time_since_epoch());
    std::fprintf(file, "\n],\"otherData\":{\"steady_epoch_ns\":%lld}}\n",
                 static_cast<long long>(epoch.count()));
    std::fclose(file);
}

void Clock::add_domain(Scheduler& scheduler) {
    assert(!started_ && "domains must all exist before the clock first runs");
    auto domain = std::make_unique<Domain>();
    domain->scheduler = &scheduler;
    domain->index = static_cast<u32>(domains_.size());
    scheduler.join_clock(*this);
    domains_.push_back(std::move(domain));

    // From the leader, nothing; from a follower, the lookahead.
    const std::size_t count = domains_.size();
    for (const auto& each : domains_) {
        each->outgoing.resize(count);
        each->outgoing_items.resize(count);
        each->arrival_items.resize(count);
        each->taking_items.resize(count);
        each->pending_items.resize(count);
        each->waited_on.assign(count, {});
    }
    latency_.assign(count * count, lookahead_);
    for (std::size_t to = 0; to < count; ++to) {
        latency_[to] = 0;
    }
}

void Clock::set_latency(Scheduler& from, Scheduler& to, Tick latency) {
    assert(!started_ && "latencies must be set before the clock first runs");
    assert(domain_of(from).index != 0 && latency > 0);
    latency_[domain_of(from).index * domains_.size() + domain_of(to).index] = latency;
}

Tick Clock::latency(u32 from, u32 to) const {
    return latency_[from * domains_.size() + to];
}

// How far `to` may run before it could hear from `from`: never, for a follower that can't send it
// anything, by its latency or by being quiet towards the leader.
Tick Clock::bound(const Domain& from, const Domain& to) const {
    const Tick latency = this->latency(from.index, to.index);
    if (latency == never || (to.index == 0 && from.quiet.load(std::memory_order_relaxed))) {
        return never;
    }
    Tick reached = from.time.load(std::memory_order_acquire);
    if (to.index == 0 && from.quiet_but_for_cause.load(std::memory_order_relaxed)) {
        // The cause's time is read first: what it sends after that is no earlier than it, so a
        // cause this misses can't be one the leader has been let past.
        const Domain& cause = *domains_[from.cause];
        const Tick cause_latency = this->latency(cause.index, from.index);
        const Tick cause_reached = cause.time.load(std::memory_order_acquire);
        const Tick last_cause = from.last_cause->load(std::memory_order_acquire);
        const Tick handled = from.time.load(std::memory_order_acquire);
        const Tick settled_after = from.settled_after->load(std::memory_order_acquire);
        if (cause_latency != never && last_cause < never - cause_latency &&
            handled > last_cause + cause_latency && handled > settled_after) {
            reached = std::max(handled, cause_reached + cause_latency);
        }
    }
    return reached >= never - latency ? never : reached + latency;
}

void Clock::quiet_but_for(Scheduler& follower, Scheduler& cause,
                          const std::atomic<Tick>& last_cause,
                          const std::atomic<Tick>& settled_after) {
    Domain& domain = domain_of(follower);
    assert(domain.index != 0 && !started_);
    domain.cause = domain_of(cause).index;
    domain.last_cause = &last_cause;
    domain.settled_after = &settled_after;
}

void Clock::set_quiet_but_for_cause(Scheduler& follower, bool quiet) {
    Domain& domain = domain_of(follower);
    assert(domain.index != 0 && (!quiet || domain.last_cause != nullptr));
    domain.quiet_but_for_cause.store(quiet, std::memory_order_relaxed);
}

void Clock::set_quiet(Scheduler& follower, bool quiet) {
    Domain& domain = domain_of(follower);
    assert(domain.index != 0);
    domain.quiet.store(quiet, std::memory_order_relaxed);
}

void Clock::set_quiet_by_rule(Scheduler& follower, bool quiet) {
    Domain& domain = domain_of(follower);
    assert(domain.index != 0);
    domain.quiet_by_rule.store(quiet, std::memory_order_relaxed);
    domain.quiet.store(quiet, std::memory_order_relaxed);
}

u64 Clock::late_messages(Scheduler& follower) {
    return domain_of(follower).late.load(std::memory_order_relaxed);
}

u64 Clock::sent_to_leader(Scheduler& follower) {
    return domain_of(follower).to_leader.load(std::memory_order_relaxed);
}

void Clock::cut_steps(u64 seed) {
    for (const auto& domain : domains_) {
        domain->cut_state = seed == 0 ? 0 : (seed * 0x9E3779B97F4A7C15ull) ^ (domain->index + 1);
    }
}

void Clock::set_time(Tick time) {
    time_ = time;
    target_ = time;
    for (const auto& domain : domains_) {
        domain->time = time;
    }
}

Clock::Stats Clock::stats() const {
    Stats stats;
    stats.held = held_;
    stats.reading = reading_;
    const std::lock_guard lock{waits_lock_};
    for (const auto& domain : domains_) {
        stats.running.push_back(domain->running);
        stats.messages.push_back(domain->messages);
        stats.held_by.push_back(domain->held_by);
        stats.reads.push_back(domain->reads);
        stats.read_waits.push_back(domain->read_waits);
        stats.waited_on.push_back(domain->waited_on);
    }
    return stats;
}

Clock::Domain& Clock::domain_of(const Scheduler& scheduler) {
    for (const auto& domain : domains_) {
        if (domain->scheduler == &scheduler) {
            return *domain;
        }
    }
    throw std::logic_error{"that scheduler isn't one of this clock's domains"};
}

u32 Clock::add_handler(Handler handler) {
    handlers_.push_back(std::move(handler));
    return static_cast<u32>(handlers_.size() - 1);
}

u32 Clock::add_stream(Scheduler& to, std::function<bool(const u128&)> accept,
                      std::function<void()> accepted) {
    stream_domains_.push_back(domain_of(to).index);
    streams_.push_back(std::move(accept));
    streams_accepted_.push_back(std::move(accepted));
    streams_run_.emplace_back();
    return static_cast<u32>(streams_.size() - 1);
}

void Clock::set_stream_run(u32 stream,
                           std::function<std::size_t(std::span<const u128>)> accept_run) {
    assert(!started_);
    streams_run_[stream] = std::move(accept_run);
}

void Clock::arrive(Domain& from, const Domain& to, const Message& message) {
    from.outgoing[to.index].push_back(message);
}

// Gives each domain what `from` has sent it, in one lock each, before `from` publishes a time
// that would let it run as far as those messages.
std::size_t Clock::in_flight() {
    std::size_t count = 0;
    for (const auto& domain : domains_) {
        hand_over(*domain);
    }
    for (const auto& domain : domains_) {
        take_arrivals(*domain);
        for (std::size_t i = domain->delivered; i < domain->pending.size(); ++i) {
            count += domain->pending[i].count == 0 ? 1 : domain->pending[i].count;
        }
    }
    return count;
}

void Clock::hand_over(Domain& from) {
    for (std::size_t index = 0; index < from.outgoing.size(); ++index) {
        std::vector<Message>& batch = from.outgoing[index];
        if (batch.empty()) {
            continue;
        }
        Domain& to = *domains_[index];
        std::vector<u128>& items = from.outgoing_items[index];
        {
            const std::lock_guard lock{to.arrivals_lock};
            to.arrivals.insert(to.arrivals.end(), batch.begin(), batch.end());
            std::vector<u128>& arrived = to.arrival_items[from.index];
            arrived.insert(arrived.end(), items.begin(), items.end());
            to.has_arrivals.store(true, std::memory_order_release);
        }
        batch.clear();
        items.clear();
    }
}

void Clock::room(u32 stream) {
    Domain& domain = *domains_[stream_domains_[stream]];
    if (domain.held_until == waiting_for_room) {
        domain.held_until = 0;
        domain.scheduler->end_run_early();
    }
}

void Clock::post(Scheduler& from, Scheduler& to, u32 handler, const Arguments& arguments) {
    post(domain_of(from).index, domain_of(to).index, handler, arguments);
}

void Clock::send(Scheduler& from, u32 stream, const u128& item) {
    send(domain_of(from).index, stream, item);
}

// A message a domain promised never to send would arrive after its receiver had run past it, so
// sending one is a mistake in how the machine was built, or in a device's quiet.
void Clock::check_route(const Domain& sender, u32 receiver) const {
    if (latency(sender.index, receiver) == never) {
        throw std::logic_error{"a domain sent a message on a route it was built without"};
    }
    if (receiver == 0) {
        sender.to_leader.fetch_add(1, std::memory_order_relaxed);
        if (sender.quiet.load(std::memory_order_relaxed)) {
            if (!sender.quiet_by_rule.load(std::memory_order_relaxed)) {
                throw std::logic_error{"a quiet domain sent the leader a message"};
            }
            sender.late.fetch_add(1, std::memory_order_relaxed);
        }
    }
}

void Clock::post(u32 from, u32 to, u32 handler, const Arguments& arguments) {
    Domain& sender = *domains_[from];
    const Domain& receiver = *domains_[to];
    check_route(sender, receiver.index);
    ++sender.messages;
    const Tick time = sender.scheduler->now() + latency(sender.index, receiver.index);
    sender.outgoing_items[receiver.index].push_back(std::bit_cast<u128>(arguments));

    // Straight after a call of the same handler at the same time, it joins that one's message.
    std::vector<Message>& outgoing = sender.outgoing[receiver.index];
    if (!outgoing.empty()) {
        Message& last = outgoing.back();
        if (last.is_stream == 0 && last.target == handler && last.time == time &&
            last.sequence + last.count == sender.sent) {
            ++last.count;
            ++sender.sent;
            return;
        }
    }
    arrive(sender, receiver, Message{time, sender.index, sender.sent++, handler, 0, 1});
}

void Clock::post_many(u32 from, u32 to, u32 handler, std::span<const Arguments> arguments) {
    if (arguments.empty()) {
        return;
    }
    Domain& sender = *domains_[from];
    const Domain& receiver = *domains_[to];
    check_route(sender, receiver.index);
    const auto count = static_cast<u32>(arguments.size());
    sender.messages += count;
    const Tick time = sender.scheduler->now() + latency(sender.index, receiver.index);
    std::vector<u128>& items = sender.outgoing_items[receiver.index];
    for (const Arguments& each : arguments) {
        items.push_back(std::bit_cast<u128>(each));
    }

    // Each joins the one before, as post() would have it, the first perhaps a message already sent.
    std::vector<Message>& outgoing = sender.outgoing[receiver.index];
    if (!outgoing.empty()) {
        Message& last = outgoing.back();
        if (last.is_stream == 0 && last.target == handler && last.time == time &&
            last.sequence + last.count == sender.sent) {
            last.count += count;
            sender.sent += count;
            return;
        }
    }
    arrive(sender, receiver, Message{time, sender.index, sender.sent, handler, 0, count});
    sender.sent += count;
}

void Clock::send(u32 from, u32 stream, const u128& item) {
    Domain& sender = *domains_[from];
    const u32 receiver = stream_domains_[stream];
    check_route(sender, receiver);
    ++sender.messages;
    const Tick time = sender.scheduler->now() + latency(sender.index, receiver);
    sender.outgoing_items[receiver].push_back(item);

    // Straight after an item to the same stream at the same time, it joins that one's message.
    std::vector<Message>& outgoing = sender.outgoing[receiver];
    if (!outgoing.empty()) {
        Message& last = outgoing.back();
        if (last.is_stream != 0 && last.target == stream && last.time == time &&
            last.sequence + last.count == sender.sent) {
            ++last.count;
            ++sender.sent;
            return;
        }
    }
    arrive(sender, *domains_[receiver], Message{time, sender.index, sender.sent++, stream, 1, 1});
}

void Clock::send_run(u32 from, u32 stream, std::span<const u128> items) {
    if (items.empty()) {
        return;
    }
    Domain& sender = *domains_[from];
    const u32 receiver = stream_domains_[stream];
    check_route(sender, receiver);
    const auto count = static_cast<u32>(items.size());
    sender.messages += count;
    const Tick time = sender.scheduler->now() + latency(sender.index, receiver);
    std::vector<u128>& sent = sender.outgoing_items[receiver];
    sent.insert(sent.end(), items.begin(), items.end());

    // After items to the same stream at the same time, they join that message, as each would.
    std::vector<Message>& outgoing = sender.outgoing[receiver];
    if (!outgoing.empty()) {
        Message& last = outgoing.back();
        if (last.is_stream != 0 && last.target == stream && last.time == time &&
            last.sequence + last.count == sender.sent) {
            last.count += count;
            sender.sent += count;
            return;
        }
    }
    arrive(sender, *domains_[receiver], Message{time, sender.index, sender.sent, stream, 1, count});
    sender.sent += count;
}

// The furthest a domain can run without missing anything sent to it.
Tick Clock::safe_time(const Domain& domain) const {
    Tick safe = target_.load(std::memory_order_acquire);
    for (const auto& other : domains_) {
        if (other.get() == &domain) {
            continue;
        }
        Tick limit = bound(*other, domain);
        if (domain.index == 0 && limit != never) {
            limit = limit > leader_pass_ ? limit - leader_pass_ : 0; // Room to pass a stop
        }
        safe = std::min(safe, limit);
    }
    return safe;
}

// Merges what has arrived into the pending messages, in order. When each arrived doesn't matter,
// since the order is the messages' own.
void Clock::take_arrivals(Domain& domain) {
    if (!domain.has_arrivals.load(std::memory_order_acquire)) {
        return;
    }
    std::vector<Message>& arrived = domain.taking;
    {
        domain.has_arrivals.store(false, std::memory_order_relaxed);
        const std::lock_guard lock{domain.arrivals_lock};
        arrived.swap(domain.arrivals);
        domain.taking_items.swap(domain.arrival_items);
    }
    for (std::size_t sender = 0; sender < domain.taking_items.size(); ++sender) {
        if (!domain.taking_items[sender].empty()) {
            domain.pending_items[sender].append(domain.taking_items[sender]);
        }
    }
    if (arrived.empty()) {
        return;
    }
    // Each sender's batches come in order, so usually they all go on the end as they are.
    const auto order = [](const Message& a, const Message& b) { return before(a, b); };
    if (!std::ranges::is_sorted(arrived, order)) {
        std::ranges::sort(arrived, order);
    }
    compact(domain, false);
    const auto middle = static_cast<std::ptrdiff_t>(domain.pending.size());
    const bool in_order = domain.delivered == domain.pending.size() ||
                          !before(arrived.front(), domain.pending.back());
    domain.pending.insert(domain.pending.end(), arrived.begin(), arrived.end());
    if (!in_order) {
        std::inplace_merge(domain.pending.begin() + static_cast<std::ptrdiff_t>(domain.delivered),
                           domain.pending.begin() + middle, domain.pending.end(), order);
    }
    arrived.clear(); // Keeping its room for next time
}

// Drops the messages already delivered from the front of pending: always, or once they're at
// least half of it, so that a long queue of items waiting for room isn't moved at every step.
void Clock::compact(Domain& domain, bool always) {
    if (!always && domain.delivered * 2 < domain.pending.size()) {
        return;
    }
    domain.pending.erase(domain.pending.begin(),
                         domain.pending.begin() + static_cast<std::ptrdiff_t>(domain.delivered));
    domain.delivered = 0;
}

Tick Clock::next_delivery(const Domain& domain) const {
    if (domain.delivered == domain.pending.size()) {
        return never;
    }
    return std::max(domain.pending[domain.delivered].time, domain.held_until);
}

// Hands over everything due by now, in order. A stream item that finds no room waits, and so does
// everything behind it, which keeps the order.
void Clock::deliver(Domain& domain, Tick now) {
    // A handler or stream may take in arrivals, which can move pending, so each item looks its
    // message up again.
    const auto current = [&domain]() -> Message& { return domain.pending[domain.delivered]; };
    while (domain.delivered < domain.pending.size() && current().time <= now) {
        const u32 sender = current().sender;
        const u32 target = current().target;
        if (current().is_stream != 0) {
            ItemQueue& items = domain.pending_items[sender];
            const auto& accept = streams_[target];
            bool any = false;
            // A stream that can takes the message's items in one go, as many as it has room
            // for; they're together in the queue.
            if (const auto& accept_run = streams_run_[target];
                accept_run && !det_log::on && current().count > 1) {
                const std::size_t taken = accept_run(
                    std::span<const u128>{items.items.data() + items.head, current().count});
                if (taken > 0) {
                    any = true;
                    items.pop(taken);
                    current().count -= static_cast<u32>(taken);
                    current().sequence += taken;
                }
            }
            while (current().count > 0 && accept(items.front())) {
                any = true;
                det_log::note(static_cast<det_log::Stream>(det_log::delivered_0 + domain.index),
                              current().time, (u64{sender} << 32) | target, items.front().dwords[0],
                              items.front().dwords[1]);
                items.pop();
                --current().count;
                ++current().sequence;
            }
            if (any && streams_accepted_[target]) {
                streams_accepted_[target]();
            }
            if (current().count > 0) {
                domain.held_until =
                    domain.scheduler->has_processes() ? now + retry_delay : waiting_for_room;
                break;
            }
            domain.held_until = 0;
        } else {
            ItemQueue& items = domain.pending_items[sender];
            const auto& handle = handlers_[target];
            while (current().count > 0) {
                const auto arguments = std::bit_cast<Arguments>(items.front());
                det_log::note(static_cast<det_log::Stream>(det_log::delivered_0 + domain.index),
                              current().time, (u64{sender} << 32) | target | (u64{1} << 63),
                              items.front().dwords[0], items.front().dwords[1]);
                items.pop();
                --current().count;
                ++current().sequence;
                handle(arguments);
            }
        }
        ++domain.delivered;
    }
    domain.scheduler->note_happening();
}

void Clock::publish(Domain& domain, Tick time) {
    hand_over(domain);
    domain.time.store(time, std::memory_order_release);
    progress_.fetch_add(1, std::memory_order_acq_rel);
    progress_.notify_all();
}

void Clock::wait_for_progress(u64 seen) {
    for (int i = 0; i < spins_before_sleeping; ++i) {
        if (progress_.load(std::memory_order_acquire) != seen) {
            return;
        }
        relax();
    }
    progress_.wait(seen, std::memory_order_acquire);
}

// Runs a domain to `safe`, in segments that end where messages are due. A step goes no further
// than a quarter of the lookahead, so that a domain shows its progress while the others still
// have room to run. With whole lookaheads, each domain ran while the others waited for it.
void Clock::step(Domain& domain, Tick safe) {
    const Tick from = domain.time.load(std::memory_order_relaxed);
    const u8 bound =
        tracing_ ? (from + lookahead_ / 4 < safe ? bounded_by_step : bound_of(domain, safe)) : 0;
    safe = std::min(safe, from + lookahead_ / 4);
    if (domain.cut_state != 0 && safe > from + 1) {
        u64& state = domain.cut_state; // A xorshift, one for each domain, whichever thread runs it
        state ^= state << 13;
        state ^= state >> 7;
        state ^= state << 17;
        safe = from + 1 + state % (safe - from);
    }
    const auto started = host_now();
    take_arrivals(domain);
    for (;;) {
        // Messages due exactly at `safe` wait for the next step, which delivers them before the
        // events at that time, as every delivery is.
        // A run can end early, where a reader made room for an item waiting for it.
        const Tick next = next_delivery(domain);
        const Tick due = std::min(next, safe);
        // Where it's safe to stop can depend on the host, so the leader may pass it, short of
        // the next message.
        const Tick pass = domain.index == 0 && due < next ? std::min(leader_pass_, next - due) : 0;
        const Tick reached = domain.scheduler->run_until(due, pass);
        domain.scheduler->reach(reached);
        if (reached >= safe) {
            break;
        }
        deliver(domain, reached);
    }
    domain.running += host_since(started);
    if (tracing_) {
        trace(domain, 's', bound, started, from, safe);
    }
    publish(domain, safe);
}

// Steps a follower as far as is safe, if no other thread is stepping it, and returns whether it
// moved. A follower usually runs on its own thread, but the leader steps it itself when it
// needs it to catch up for a read, which saves handing over between threads. Which thread runs
// a step doesn't change what it does.
bool Clock::try_step(Domain& domain) {
    if (safe_time(domain) <= domain.time.load(std::memory_order_acquire) ||
        domain.stepping.exchange(true, std::memory_order_acquire)) {
        return false;
    }
    bool moved = false;
    try {
        const Tick safe = safe_time(domain);
        if (domain.failure == nullptr && safe > domain.time.load(std::memory_order_relaxed)) {
            step(domain, safe);
            moved = true;
        }
    } catch (...) {
        domain.failure = std::current_exception();
        publish(domain, never); // So nothing waits for it
    }
    domain.stepping.store(false, std::memory_order_release);
    return moved;
}

// A failed domain publishes `never` after storing its exception, so seeing that time makes the
// exception safe to read from any thread.
void Clock::rethrow_failure(const Domain& domain) const {
    if (domain.time.load(std::memory_order_acquire) == never && domain.failure != nullptr) {
        std::rethrow_exception(domain.failure);
    }
}

void Clock::set_threads(std::size_t threads) {
    assert(!started_ && "the clock's threads must be chosen before it first runs");
    thread_count_ = threads;
}

// Steps every follower that can move and that no other thread is stepping, and returns whether
// any moved.
bool Clock::step_followers() {
    bool moved = false;
    for (std::size_t index = 1; index < domains_.size(); ++index) {
        moved = try_step(*domains_[index]) || moved;
    }
    return moved;
}

// A follower thread's loop. Thread `thread` of `n` runs followers `thread + 1`, `thread + 1 + n`
// and so on.
void Clock::work(std::size_t thread, std::size_t count) {
    for (;;) {
        const u64 seen = progress_.load(std::memory_order_acquire);
        if (stopping_) {
            return;
        }
        bool moved = false;
        for (std::size_t index = thread + 1; index < domains_.size(); index += count) {
            moved = try_step(*domains_[index]) || moved;
        }
        if (!moved) {
            // With a domain of its own, the thread's wait counts against whichever domain's time
            // keeps it from moving.
            Domain* own = count == domains_.size() - 1 ? domains_[thread + 1].get() : nullptr;
            u32 limiter = own != nullptr ? own->index : 0;
            if (own != nullptr) {
                Tick safe = target_.load(std::memory_order_acquire);
                for (const auto& other : domains_) {
                    if (other.get() != own) {
                        const Tick reached = bound(*other, *own);
                        if (reached < safe) {
                            safe = reached;
                            limiter = other->index;
                        }
                    }
                }
            }
            const auto started = host_now();
            wait_for_progress(seen);
            if (own != nullptr) {
                if (timing_) {
                    const std::lock_guard lock{waits_lock_};
                    own->waited_on[limiter] += host_since(started);
                }
                if (tracing_) {
                    const Tick at = own->time.load(std::memory_order_relaxed);
                    trace(*own, 'w', static_cast<u8>(limiter), started, at, at);
                }
            }
        }
    }
}

void Clock::start_threads() {
    const std::size_t followers = domains_.size() - 1;
    const std::size_t count = std::min(thread_count_.value_or(followers), followers);
    for (std::size_t thread = 0; thread < count; ++thread) {
        threads_.emplace_back([this, thread, count] {
            name_this_thread(count == domains_.size() - 1 ? "domain " + std::to_string(thread + 1)
                                                          : "followers " + std::to_string(thread));
            work(thread, count);
        });
    }
    started_ = true;
}

void Clock::run_until(Tick target) {
    if (domains_.size() > 1 && !started_) {
        start_threads();
    }

    Domain& leader = *domains_.front();
    target_.store(target, std::memory_order_release);
    progress_.fetch_add(1, std::memory_order_acq_rel);
    progress_.notify_all();

    const auto failed = [this] {
        for (const auto& domain : domains_) {
            rethrow_failure(*domain);
        }
    };

    // The leader runs on this thread.
    while (leader.time.load(std::memory_order_relaxed) < target) {
        const u64 seen = progress_.load(std::memory_order_acquire);
        failed();
        const Tick safe = safe_time(leader);
        if (safe > leader.time.load(std::memory_order_relaxed)) {
            step(leader, safe);
            continue;
        }
        // Held back, the leader steps the followers itself, which those without a thread need.
        Domain* furthest_behind = nullptr;
        for (std::size_t index = 1; index < domains_.size(); ++index) {
            Domain& follower = *domains_[index];
            if (furthest_behind == nullptr ||
                bound(follower, leader) < bound(*furthest_behind, leader)) {
                furthest_behind = &follower;
            }
        }
        if (furthest_behind != nullptr) {
            ++furthest_behind->held_by;
        }
        const auto started = host_now();
        if (!step_followers()) {
            wait_for_progress(seen);
        }
        held_ += host_since(started);
        if (tracing_) {
            const Tick at = leader.time.load(std::memory_order_relaxed);
            trace(leader, 'h',
                  furthest_behind != nullptr ? static_cast<u8>(furthest_behind->index) : 0, started,
                  at, at);
        }
    }

    // Then every follower catches up, so that the whole machine stands at `target`.
    for (;;) {
        const u64 seen = progress_.load(std::memory_order_acquire);
        failed();
        const bool all_there = std::ranges::all_of(domains_, [target](const auto& domain) {
            return domain->time.load(std::memory_order_acquire) >= target;
        });
        if (all_there) {
            break;
        }
        if (!step_followers()) {
            wait_for_progress(seen);
        }
    }
    time_ = target;
}

void Clock::synchronize(Scheduler& from, Scheduler& to, const std::function<void()>& action) {
    Domain& leader = domain_of(from);
    Domain& follower = domain_of(to);
    if (leader.index != 0) {
        throw std::logic_error{"only the leading domain can wait for another"};
    }

    // Everything the leader has done and sent comes before its present time, so the follower can
    // run up to it, and no further until the leader moves on.
    ++follower.reads;
    const Tick now = from.now();
    from.note_remote_read(now);
    if (now > leader.time.load(std::memory_order_relaxed)) {
        publish(leader, now);
    } else {
        hand_over(leader); // What it sent just now must still reach the follower
    }
    // Most reads find the follower there already, and needn't look at the host's clock, which
    // costs more than the rest of such a read.
    if (follower.time.load(std::memory_order_acquire) < now || tracing_) {
        const auto started = host_now();
        if (follower.time.load(std::memory_order_acquire) < now) {
            ++follower.read_waits;
        }
        for (;;) {
            const u64 seen = progress_.load(std::memory_order_acquire);
            rethrow_failure(follower);
            if (follower.time.load(std::memory_order_acquire) >= now) {
                break;
            }
            // The follower may need another to move first, which may have no thread of its own.
            if (!try_step(follower) && !step_followers()) {
                wait_for_progress(seen);
            }
        }
        reading_ += host_since(started);
        if (tracing_) {
            trace(leader, 'r', static_cast<u8>(follower.index), started, now, now);
        }
    }
    rethrow_failure(follower);

    // The follower is held where it stands, so this thread can take its part. Messages due now,
    // such as the leader's own writes just before, land first, as they would before its events.
    take_arrivals(follower);
    if (next_delivery(follower) <= now) {
        deliver(follower, now);
    }
    action();
}

void Clock::serialize(StateArchive& archive) {
    for (const auto& domain : domains_) {
        hand_over(*domain); // Anything sent between runs
    }
    for (const auto& domain : domains_) {
        take_arrivals(*domain);
        compact(*domain, true);

        // Saved as one message per stream item, as they were once sent.
        std::vector<SavedMessage> saved;
        if (!archive.loading()) {
            std::vector<std::size_t> taken(domains_.size(), 0);
            for (const Message& message : domain->pending) {
                const SavedMessage base{message.time,   message.sender,    message.sequence,
                                        message.target, message.is_stream, {},
                                        u128{}};
                const ItemQueue& items = domain->pending_items[message.sender];
                for (u32 i = 0; i < message.count; ++i) {
                    SavedMessage single = base;
                    single.sequence = message.sequence + i;
                    const u128 payload = items.items[items.head + taken[message.sender]++];
                    if (message.is_stream != 0) {
                        single.item = payload;
                    } else {
                        single.arguments = std::bit_cast<Arguments>(payload);
                    }
                    saved.push_back(single);
                }
            }
        }
        archive(saved, domain->sent, domain->held_until);
        if (archive.loading()) {
            domain->pending.clear();
            domain->delivered = 0;
            for (ItemQueue& items : domain->pending_items) {
                items = {};
            }
            for (const SavedMessage& single : saved) {
                domain->pending.push_back(Message{single.time, single.sender, single.sequence,
                                                  single.target, single.is_stream, 1});
                domain->pending_items[single.sender].items.push_back(
                    single.is_stream != 0 ? single.item : std::bit_cast<u128>(single.arguments));
            }
        }
    }
}
