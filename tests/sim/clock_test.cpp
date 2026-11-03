#include "machine/machine.h"
#include "sim/port.h"
#include "sim/process.h"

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

    Output<int> output;

    void serialize(StateArchive& archive) { archive(next_); }

private:
    void main() override {
        for (;;) {
            if (output.try_push(next_)) {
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

    Input<int> input;

private:
    void main() override {
        for (;;) {
            if (const auto value = input.try_pop()) {
                trace_.push_back({*value, now()});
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

    // Records the time a call arrives, which is the caller's time, or a boundary's.
    void hear(int value) { heard.push_back({value, scheduler_.now()}); }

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

std::vector<Received> channel_trace(bool split) {
    MachineBuilder m{Scheduler::default_slice, window};
    auto& source = m.add<Source>();
    if (split) {
        m.use_domain(1);
    }
    std::vector<Received> trace;
    auto& sink = m.add<Sink>(trace);
    m.connect(source.output, sink.input, "pipe", 4);

    Machine machine = m.build();
    machine.run_until(5000);
    return trace;
}

} // namespace

template <> struct Catch::StringMaker<Received> {
    static std::string convert(const Received& received) {
        return std::to_string(received.value) + "@" + std::to_string(received.time);
    }
};

TEST_CASE("a channel between domains delivers everything, in order, from a boundary on") {
    const auto trace = channel_trace(true);

    REQUIRE(trace.size() > 50);
    for (std::size_t i = 0; i < trace.size(); ++i) {
        CHECK(trace[i].value == static_cast<int>(i + 1));
    }
    // Nothing can arrive before the first boundary.
    CHECK(trace.front().time >= window);
}

TEST_CASE("threaded runs repeat exactly") {
    const auto first = channel_trace(true);
    for (int run = 0; run < 20; ++run) {
        REQUIRE(channel_trace(true) == first);
    }
}

TEST_CASE("one domain is unchanged by the clock existing elsewhere") {
    const auto alone = channel_trace(false);

    REQUIRE(!alone.empty());
    CHECK(alone.front().time < window); // Nothing waits for a boundary.
}

TEST_CASE("a link to another domain arrives at the next boundary, in order") {
    MachineBuilder m{Scheduler::default_slice, window};
    auto& sender = m.add<Ticker>(Tick{40});
    m.use_domain(1);
    auto& listener = m.add<Ticker>(Tick{1000000});
    sender.on_tick = m.link(&sender, &listener, [&listener](int value) { listener.hear(value); });
    listener.on_tick = [](int) {};

    Machine machine = m.build();
    machine.run_until(450);

    // Ticks at 40 and 80 arrive at 100, at 120 and 160 at 200, and so on. The last window ends
    // at the target, 450.
    const std::vector<Received> expected = {{1, 100}, {2, 100},  {3, 200}, {4, 200},
                                            {5, 300}, {6, 300},  {7, 300}, {8, 400},
                                            {9, 400}, {10, 450}, {11, 450}};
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

TEST_CASE("reaching into another domain waits for a boundary, and sees it as it is there") {
    MachineBuilder m{Scheduler::default_slice, window};
    auto& counter = m.add<Counter>();
    auto& reg = m.add<Register>();
    counter.target = &reg;
    m.use_domain(1);
    auto& reader = m.add<Reader>();
    reader.target = &m.reach(&reader, reg);

    Machine machine = m.build();
    machine.run_until(450);

    // The reader asks at 30, waits for 100, and sees what the counter wrote by then: 14 at 98.
    // It asks again at 130 and gets its answer at 200, and so on.
    const std::vector<Received> expected = {{14, 100}, {28, 200}, {42, 300}, {57, 400}};
    CHECK(reader.seen == expected);
}

TEST_CASE("a viewed register reads as it was at the last boundary, without waiting") {
    MachineBuilder m{Scheduler::default_slice, window};
    auto& counter = m.add<Counter>();
    auto& reg = m.add<Register>();
    counter.target = &reg;
    m.use_domain(1);
    auto& reader = m.add<Reader>();
    reader.target = &m.reach(&reader, reg, {{0, 4}});

    Machine machine = m.build();
    machine.run_until(290);

    // Each read answers at once, with what the counter had written by the boundary before.
    const std::vector<Received> expected = {{0, 30},   {0, 60},   {0, 90},   {14, 120}, {14, 150},
                                            {14, 180}, {28, 210}, {28, 240}, {28, 270}};
    CHECK(reader.seen == expected);
}

TEST_CASE("a machine with two domains saves and resumes exactly") {
    const auto build = [](std::vector<Received>& trace) {
        MachineBuilder m{Scheduler::default_slice, window};
        auto& source = m.add<Source>();
        m.use_domain(1);
        auto& sink = m.add<Sink>(trace);
        m.connect(source.output, sink.input, "pipe", 4);
        return m.build();
    };

    std::vector<Received> whole;
    Machine uninterrupted = build(whole);
    uninterrupted.run_until(1000);
    const std::vector<u8> state = uninterrupted.save_state();
    const std::size_t saved_at = whole.size();
    uninterrupted.run_until(3000);

    std::vector<Received> resumed_trace;
    Machine resumed = build(resumed_trace);
    resumed.load_state(state);
    resumed.run_until(3000);

    REQUIRE(!resumed_trace.empty());
    INFO("resumed from " << resumed_trace.front().value << " at " << resumed_trace.front().time
                         << ", saved after " << saved_at);
    CHECK(std::vector<Received>(whole.begin() + static_cast<std::ptrdiff_t>(saved_at),
                                whole.end()) == resumed_trace);
}

TEST_CASE("the clock reports host time for each domain") {
    MachineBuilder m{Scheduler::default_slice, window};
    auto& source = m.add<Source>();
    m.use_domain(1);
    std::vector<Received> trace;
    auto& sink = m.add<Sink>(trace);
    m.connect(source.output, sink.input, "pipe", 4);

    Machine machine = m.build();
    machine.run_until(5000);

    const auto time = machine.host_time();
    REQUIRE(time.has_value());
    REQUIRE(time->running.size() == 2);
    CHECK(time->running[0].count() > 0);
    CHECK(time->running[1].count() > 0);
}
