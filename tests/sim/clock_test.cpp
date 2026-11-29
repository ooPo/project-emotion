#include "machine/machine.h"
#include "sim/port.h"
#include "sim/process.h"

#include <algorithm>
#include <atomic>
#include <catch2/catch_test_macros.hpp>
#include <functional>
#include <string>
#include <vector>

namespace {

constexpr Tick window = 100;

struct Received {
    int value;
    Tick time;

    bool operator==(const Received&) const = default;
};

// Keeps its state in members and parks at the top of its loop, as a CPU does, so that a saved
// state can resume it.
class Source : public Process {
public:
    explicit Source(Scheduler& scheduler) : Process{scheduler, "source", 1} {}

    Output<u128> output;

    void serialize(StateArchive& archive) { archive(next_); }

private:
    void main() override {
        for (;;) {
            u128 item{};
            item.words[0] = static_cast<u32>(next_);
            if (output.try_push(item)) {
                ++next_;
            }
            wait_parked(3 + next_ % 7);
        }
    }

    int next_ = 1;
};

class Sink : public Process {
public:
    Sink(Scheduler& scheduler, std::vector<Received>& trace)
        : Process{scheduler, "sink", 1}, trace_{trace} {}

    Input<u128> input;

private:
    void main() override {
        for (;;) {
            if (const auto item = input.try_pop()) {
                trace_.push_back({static_cast<int>(item->words[0]), now()});
            }
            wait_parked(5);
        }
    }

    std::vector<Received>& trace_;
};

// Fires a callback every so often, and records when calls arrive.
class Ticker : public Process {
public:
    Ticker(Scheduler& scheduler, Tick every)
        : Process{scheduler, "ticker", 1}, scheduler_{scheduler}, every_{every} {}

    std::function<void(int)> on_tick;
    std::vector<Received> heard;

    // Records the time a call arrives.
    void hear(int value) { heard.push_back({value, scheduler_.now()}); }
    // Its domain's time, and something to do there later.
    Tick time() const { return scheduler_.now(); }
    void later(Tick at, std::function<void()> action) {
        scheduler_.schedule(at, std::move(action));
    }

private:
    void main() override {
        for (int i = 1;; ++i) {
            wait(every_);
            on_tick(i);
        }
    }

    Scheduler& scheduler_;
    Tick every_;
};

// A register that a process in another domain reads.
class Register : public IoDevice {
public:
    u32 value = 0;

    u128 read(u32, unsigned) override {
        u128 result{};
        result.words[0] = value;
        return result;
    }
    void write(u32, unsigned, u128 written) override { value = written.words[0]; }
};

class Counter : public Process {
public:
    explicit Counter(Scheduler& scheduler) : Process{scheduler, "counter", 1} {}

    Register* target = nullptr;

private:
    void main() override {
        for (u32 i = 1;; ++i) {
            wait(7);
            target->value = i;
        }
    }
};

class Reader : public Process {
public:
    explicit Reader(Scheduler& scheduler) : Process{scheduler, "reader", 1} {}

    IoDevice* target = nullptr;
    std::vector<Received> seen;

private:
    void main() override {
        for (;;) {
            wait(30);
            const auto value = static_cast<int>(target->read(0, 4).words[0]);
            seen.push_back({value, now()});
        }
    }
};

// A follower's switch, which the leader turns on through a reach, as the EE writes the GS's IMR.
// While off, the follower can't send, and with `quiet`, tells the clock so.
class Gate : public IoDevice {
public:
    bool open = false;
    std::function<void(bool)> on_quiet;

    u128 read(u32, unsigned) override { return {}; }
    void write(u32, unsigned, u128 written) override {
        open = written.words[0] != 0;
        if (on_quiet) {
            on_quiet(!open);
        }
    }
};

// Writes `value` to its target at `at`, then idles.
class Opener : public Process {
public:
    Opener(Scheduler& scheduler, Tick at, u32 value)
        : Process{scheduler, "opener", 1}, at_{at}, value_{value} {}

    IoDevice* target = nullptr;

private:
    void main() override {
        wait(at_);
        u128 value{};
        value.words[0] = value_;
        target->write(0, 4, value);
        for (;;) {
            wait(1000);
        }
    }

    Tick at_;
    u32 value_;
};

// A follower ticking every 40, which calls the leader through its gate, opened at 500.
std::vector<Received> gated_trace(bool quiet, bool cheat = false) {
    MachineBuilder m{Scheduler::default_slice, window};
    auto& listener = m.add<Ticker>(Tick{1000000});
    auto& opener = m.add<Opener>(Tick{500}, 1u);
    listener.on_tick = [](int) {};
    m.use_domain(1);
    auto& sender = m.add<Ticker>(Tick{40});
    auto& gate = m.add<Gate>();
    const auto call = m.link(&sender, &listener, [&listener](int value) { listener.hear(value); });
    sender.on_tick = [&gate, call, cheat](int value) {
        if (gate.open || cheat) {
            call(value);
        }
    };
    opener.target = &m.reach(&opener, gate);
    if (quiet) {
        gate.on_quiet = m.quieter(&gate);
        gate.on_quiet(true);
    }

    Machine machine = m.build();
    machine.run_until(1000);
    return listener.heard;
}

enum class Split { LeaderToFollower, FollowerToLeader };

// A source feeding a sink, run to 5,000 in steps of `step`.
std::vector<Received> channel_trace(Split split, Tick step = 5000) {
    MachineBuilder m{Scheduler::default_slice, window};
    std::vector<Received> trace;
    if (split == Split::FollowerToLeader) {
        auto& sink = m.add<Sink>(trace);
        m.use_domain(1);
        auto& source = m.add<Source>();
        m.connect(source.output, sink.input, "pipe", 4);
    } else {
        auto& source = m.add<Source>();
        m.use_domain(1);
        auto& sink = m.add<Sink>(trace);
        m.connect(source.output, sink.input, "pipe", 4);
    }

    Machine machine = m.build();
    for (Tick time = step; time <= 5000; time += step) {
        machine.run_until(time);
    }
    return trace;
}

// A reader in the leading domain, sampling a counter in another. (In one domain, processes run
// in slices, so the reader would see the counter as it was a slice ago.)
std::vector<Received> read_trace() {
    MachineBuilder m{Scheduler::default_slice, window};
    auto& reader = m.add<Reader>();
    m.use_domain(1);
    auto& counter = m.add<Counter>();
    auto& reg = m.add<Register>();
    counter.target = &reg;
    reader.target = &m.reach(&reader, reg);

    Machine machine = m.build();
    machine.run_until(200);
    return reader.seen;
}

} // namespace

template <> struct Catch::StringMaker<Received> {
    static std::string convert(const Received& received) {
        return std::to_string(received.value) + "@" + std::to_string(received.time);
    }
};

TEST_CASE("a channel from the leader delivers everything, in order, without delay") {
    const auto trace = channel_trace(Split::LeaderToFollower);

    REQUIRE(trace.size() > 50);
    for (std::size_t i = 0; i < trace.size(); ++i) {
        CHECK(trace[i].value == static_cast<int>(i + 1));
    }
    CHECK(trace.front().time < window);
}

TEST_CASE("a channel from a follower delivers everything, in order, a lookahead late") {
    const auto trace = channel_trace(Split::FollowerToLeader);

    REQUIRE(trace.size() > 50);
    for (std::size_t i = 0; i < trace.size(); ++i) {
        CHECK(trace[i].value == static_cast<int>(i + 1));
    }
    CHECK(trace.front().time >= window);
}

TEST_CASE("threaded runs repeat exactly") {
    const auto first = channel_trace(Split::FollowerToLeader);
    for (int run = 0; run < 20; ++run) {
        REQUIRE(channel_trace(Split::FollowerToLeader) == first);
    }
}

TEST_CASE("threaded runs don't depend on where runs stop") {
    for (const Split split : {Split::LeaderToFollower, Split::FollowerToLeader}) {
        const auto whole = channel_trace(split);
        CHECK(channel_trace(split, 50) == whole);
        CHECK(channel_trace(split, 1000) == whole);
    }
}

TEST_CASE("a link from the leader arrives at the sender's time") {
    MachineBuilder m{Scheduler::default_slice, window};
    auto& sender = m.add<Ticker>(Tick{40});
    m.use_domain(1);
    auto& listener = m.add<Ticker>(Tick{1000000});
    sender.on_tick = m.link(&sender, &listener, [&listener](int value) { listener.hear(value); });
    listener.on_tick = [](int) {};

    Machine machine = m.build();
    machine.run_until(130);

    const std::vector<Received> expected = {{1, 40}, {2, 80}, {3, 120}};
    CHECK(listener.heard == expected);
}

TEST_CASE("a link from a follower arrives a lookahead after the sender's time") {
    MachineBuilder m{Scheduler::default_slice, window};
    auto& listener = m.add<Ticker>(Tick{1000000});
    m.use_domain(1);
    auto& sender = m.add<Ticker>(Tick{40});
    sender.on_tick = m.link(&sender, &listener, [&listener](int value) { listener.hear(value); });
    listener.on_tick = [](int) {};

    Machine machine = m.build();
    machine.run_until(450);

    // Ticks at 40 to 320 arrive 100 later. The tick at 360 is due at 460, past the run.
    const std::vector<Received> expected = {{1, 140}, {2, 180}, {3, 220}, {4, 260},
                                            {5, 300}, {6, 340}, {7, 380}, {8, 420}};
    CHECK(listener.heard == expected);
}

TEST_CASE("a link in the same domain calls straight away") {
    MachineBuilder m{Scheduler::default_slice, window};
    auto& sender = m.add<Ticker>(Tick{40});
    auto& listener = m.add<Ticker>(Tick{1000000});
    sender.on_tick = m.link(&sender, &listener, [&listener](int value) { listener.hear(value); });
    listener.on_tick = [](int) {};

    Machine machine = m.build();
    machine.run_until(130);

    const std::vector<Received> expected = {{1, 40}, {2, 80}, {3, 120}};
    CHECK(listener.heard == expected);
}

TEST_CASE("reaching into another domain sees it exactly as it is at the reader's time") {
    // The counter writes every 7, so at 30 it has written 4, at 60 8, and so on.
    const std::vector<Received> expected = {{4, 30},   {8, 60},   {12, 90},
                                            {17, 120}, {21, 150}, {25, 180}};
    CHECK(read_trace() == expected);
}

TEST_CASE("a polled register in another domain answers from a read a moment old") {
    MachineBuilder m{Scheduler::default_slice, window};
    auto& reader = m.add<Reader>();
    m.use_domain(1);
    auto& counter = m.add<Counter>();
    auto& reg = m.add<Register>();
    counter.target = &reg;
    reader.target = &m.reach(&reader, reg, {{0, 4}});

    Machine machine = m.build();
    machine.run_until(9000);

    // The read at 30 waits, and sees 4. Later ones answer with it until it's `polled_age`
    // (4,096) old: the read at 4,140 waits again, and sees 591, and the one at 8,250 sees 1,178.
    REQUIRE(reader.seen.size() == 299);
    for (const Received& seen : reader.seen) {
        const int expected = seen.time < 4140 ? 4 : seen.time < 8250 ? 591 : 1178;
        CHECK(seen.value == expected);
    }
}

TEST_CASE("a machine with two domains saves and resumes exactly") {
    const auto build = [](std::vector<Received>& trace) {
        MachineBuilder m{Scheduler::default_slice, window};
        auto& sink = m.add<Sink>(trace);
        m.use_domain(1);
        auto& source = m.add<Source>();
        m.connect(source.output, sink.input, "pipe", 4);
        return m.build();
    };

    std::vector<Received> whole;
    Machine uninterrupted = build(whole);
    uninterrupted.run_until(1000);
    // A stream that never stops is always in flight, so saving looks for a quiet point a while
    // before saving with it in flight, and the run goes on from there.
    const std::vector<u8> state = uninterrupted.save_state();
    const std::size_t saved_at = whole.size();
    const Tick end = uninterrupted.latest_time() + 2000;
    uninterrupted.run_until(end);

    std::vector<Received> resumed_trace;
    Machine resumed = build(resumed_trace);
    resumed.load_state(state);
    resumed.run_until(end);

    REQUIRE(!resumed_trace.empty());
    INFO("resumed from " << resumed_trace.front().value << " at " << resumed_trace.front().time
                         << ", saved after " << saved_at);
    CHECK(std::vector<Received>(whole.begin() + static_cast<std::ptrdiff_t>(saved_at),
                                whole.end()) == resumed_trace);
}

TEST_CASE("a state saved with something in flight only loads with the same domains") {
    const auto build = [](std::vector<Received>& trace, std::size_t source_domain) {
        MachineBuilder m{Scheduler::default_slice, window};
        auto& sink = m.add<Sink>(trace);
        m.use_domain(source_domain);
        auto& source = m.add<Source>();
        m.connect(source.output, sink.input, "pipe", 4);
        return m.build();
    };

    std::vector<Received> trace;
    Machine two = build(trace, 1);
    two.run_until(1000);
    const std::vector<u8> state = two.save_state(); // The stream never stops

    std::vector<Received> other;
    Machine one = build(other, 0);
    CHECK_THROWS_AS(one.load_state(state), StateError);
    Machine same = build(other, 1);
    CHECK_NOTHROW(same.load_state(state));
}

TEST_CASE("the clock reports host time and messages for each domain") {
    MachineBuilder m{Scheduler::default_slice, window};
    auto& source = m.add<Source>();
    m.use_domain(1);
    std::vector<Received> trace;
    auto& sink = m.add<Sink>(trace);
    m.connect(source.output, sink.input, "pipe", 4);

    Machine machine = m.build();
    machine.time_host();
    machine.run_until(5000);

    const auto stats = machine.clock_stats();
    REQUIRE(stats.has_value());
    REQUIRE(stats->running.size() == 2);
    CHECK(stats->running[0].count() > 0);
    CHECK(stats->running[1].count() > 0);

    // Every item the sink took was a message from the source's domain, and some may still be
    // on their way; the sink's domain told the source's of what it took, in batches.
    CHECK(stats->messages[0] >= trace.size());
    CHECK(stats->messages[1] > 0);
    CHECK(stats->messages[1] <= trace.size());
    CHECK(stats->reads[1] == 0);
}

// Pushes whenever there's room, as a DMA channel does.
class Flood : public Process {
public:
    explicit Flood(Scheduler& scheduler) : Process{scheduler, "flood", 1} {}

    Output<u128> output;
    int pushed = 0;

private:
    void main() override {
        for (;;) {
            u128 item{};
            item.words[0] = static_cast<u32>(pushed + 1);
            if (output.try_push(item)) {
                ++pushed;
            }
            wait_parked(1);
        }
    }
};

// Takes an item now and then.
class SlowSink : public Process {
public:
    SlowSink(Scheduler& scheduler, std::vector<Received>& trace)
        : Process{scheduler, "slow sink", 1}, trace_{trace} {}

    Input<u128> input;

private:
    void main() override {
        for (;;) {
            if (const auto item = input.try_pop()) {
                trace_.push_back({static_cast<int>(item->words[0]), now()});
            }
            wait_parked(200);
        }
    }

    std::vector<Received>& trace_;
};

TEST_CASE("a writer in another domain stays no more than the channel's room ahead of its reader") {
    MachineBuilder m{Scheduler::default_slice, window};
    auto& flood = m.add<Flood>();
    m.use_domain(1);
    std::vector<Received> trace;
    auto& sink = m.add<SlowSink>(trace);
    constexpr std::size_t room = 4;
    m.connect(flood.output, sink.input, "pipe", room);

    Machine machine = m.build();
    machine.run_until(20000);

    // The channel has room for at least a lookahead of EE cycles, so the writer can be that far
    // ahead, and no further: without word of what the reader took, it would have pushed every tick.
    REQUIRE(trace.size() > 10);
    const std::size_t capacity = std::max<std::size_t>(room, window / ticks_per_ee_cycle);
    CHECK(static_cast<std::size_t>(flood.pushed) <= trace.size() + capacity);
    for (std::size_t i = 0; i < trace.size(); ++i) {
        CHECK(trace[i].value == static_cast<int>(i + 1));
    }
}

TEST_CASE("a quiet follower's messages arrive just as they would have") {
    // The gate opens at 500, so ticks from 520 to 880 arrive 100 later.
    std::vector<Received> expected;
    for (int tick = 13; tick <= 22; ++tick) {
        expected.push_back({tick, Tick(tick) * 40 + window});
    }
    CHECK(gated_trace(false) == expected);
    for (int run = 0; run < 20; ++run) {
        REQUIRE(gated_trace(true) == expected);
    }
}

namespace {

// A relay in a domain of its own, as the GS is: it's sent a count every 40 by another follower,
// as the GIF sends the GS its registers, and for one in five it calls the leader, some of those
// only after 70 more, as FINISH waits for drawing. Each count also costs it host time, so that
// it falls behind. With `promise`, it tells the clock that it calls for nothing else
// (Clock::quiet_but_for), and the leader runs on while it's behind with the rest.
std::vector<Received> relayed_trace(bool promise) {
    MachineBuilder m{Scheduler::default_slice, window};
    auto& listener = m.add<Ticker>(Tick{1000000});
    listener.on_tick = [](int) {};
    m.use_domain(1);
    auto& sender = m.add<Ticker>(Tick{40});
    m.use_domain(2);
    auto& relay = m.add<Ticker>(Tick{1000000});
    relay.on_tick = [](int) {};

    static std::atomic<Tick> last_cause;
    static std::atomic<Tick> settled_after;
    last_cause = 0;
    settled_after = 0;
    const auto call = m.link(&relay, &listener, [&listener](int value) { listener.hear(value); });
    const auto pass = m.link(&sender, &relay, [&relay, call](int value) {
        volatile int busy = 0;
        for (int i = 0; i < 20000; ++i) {
            busy = busy + i;
        }
        if (value % 5 != 0) {
            return;
        }
        if (value % 10 == 0) {
            const Tick at = relay.time() + 70;
            settled_after.store(std::max(settled_after.load(), at));
            relay.later(at, [call, value] { call(value); });
        } else {
            call(value);
        }
    });
    sender.on_tick = [&sender, pass](int value) {
        if (value % 5 == 0) {
            last_cause.store(sender.time());
        }
        pass(value);
    };
    if (promise) {
        m.quieter_but_for(&relay, &sender, last_cause, settled_after)(true);
    }

    Machine machine = m.build();
    machine.run_until(4000);
    return listener.heard;
}

} // namespace

TEST_CASE("a follower quiet but for what another sends it is heard just as it would have been") {
    const std::vector<Received> expected = relayed_trace(false);
    REQUIRE(expected.size() >= 15);
    for (int run = 0; run < 20; ++run) {
        REQUIRE(relayed_trace(true) == expected);
    }
}

TEST_CASE("a quiet follower that sends the leader anything is a mistake") {
    CHECK_THROWS(gated_trace(true, true));
}

namespace {

// Pushes several items at once, at one time, as a DMA burst does, which travel together.
class BurstSource : public Process {
public:
    explicit BurstSource(Scheduler& scheduler) : Process{scheduler, "burst source", 1} {}

    Output<u128> output;

    void serialize(StateArchive& archive) { archive(next_); }

private:
    void main() override {
        for (;;) {
            for (int i = 0; i < 1 + next_ % 5; ++i) {
                u128 item{};
                item.words[0] = static_cast<u32>(next_);
                if (!output.try_push(item)) {
                    break;
                }
                ++next_;
            }
            wait_parked(4 + next_ % 3);
        }
    }

    int next_ = 1;
};

} // namespace

TEST_CASE("a burst sent at one time arrives in order, and saves and resumes exactly") {
    const auto build = [](std::vector<Received>& trace) {
        MachineBuilder m{Scheduler::default_slice, window};
        auto& sink = m.add<Sink>(trace);
        m.use_domain(1);
        auto& source = m.add<BurstSource>();
        m.connect(source.output, sink.input, "pipe", 3); // Room for less than a burst
        return m.build();
    };

    std::vector<Received> whole;
    Machine uninterrupted = build(whole);
    uninterrupted.run_until(1000);
    // A stream that never stops is always in flight, so saving looks for a quiet point a while
    // before saving with it in flight, and the run goes on from there.
    const std::vector<u8> state = uninterrupted.save_state();
    const std::size_t saved_at = whole.size();
    const Tick end = uninterrupted.latest_time() + 2000;
    uninterrupted.run_until(end);

    for (std::size_t i = 0; i < whole.size(); ++i) {
        INFO("item " << i);
        CHECK(whole[i].value == static_cast<int>(i) + 1);
    }

    std::vector<Received> resumed_trace;
    Machine resumed = build(resumed_trace);
    resumed.load_state(state);
    resumed.run_until(end);

    REQUIRE(!resumed_trace.empty());
    CHECK(std::vector<Received>(whole.begin() + static_cast<std::ptrdiff_t>(saved_at),
                                whole.end()) == resumed_trace);
}

TEST_CASE("calls made together arrive in order, each a lookahead after the sender's time") {
    MachineBuilder m{Scheduler::default_slice, window};
    auto& listener = m.add<Ticker>(Tick{1000000});
    m.use_domain(1);
    auto& sender = m.add<Ticker>(Tick{40});
    const auto call = m.link(&sender, &listener, [&listener](int value) { listener.hear(value); });
    sender.on_tick = [call](int tick) {
        for (int i = 0; i < 3; ++i) {
            call(tick * 10 + i); // Three calls at one time, which travel as one message
        }
    };
    listener.on_tick = [](int) {};

    Machine machine = m.build();
    machine.run_until(450);

    std::vector<Received> expected;
    for (int tick = 1; tick <= 8; ++tick) {
        for (int i = 0; i < 3; ++i) {
            expected.push_back({tick * 10 + i, static_cast<Tick>(tick * 40 + 100)});
        }
    }
    CHECK(listener.heard == expected);
}

TEST_CASE("the clock leaves host time out unless it's to be reported") {
    MachineBuilder m{Scheduler::default_slice, window};
    auto& source = m.add<Source>();
    m.use_domain(1);
    std::vector<Received> trace;
    auto& sink = m.add<Sink>(trace);
    m.connect(source.output, sink.input, "pipe", 4);

    Machine machine = m.build();
    machine.run_until(5000);

    const auto stats = machine.clock_stats();
    REQUIRE(stats.has_value());
    CHECK(stats->running[0].count() == 0);
    CHECK(stats->running[1].count() == 0);
    CHECK(stats->messages[0] >= trace.size()); // Counts are kept regardless
}
