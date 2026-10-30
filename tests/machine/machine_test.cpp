#include "machine/machine.h"
#include "sim/port.h"
#include "sim/process.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <memory>
#include <vector>

namespace {

struct Received {
    int value;
    Tick time;

    bool operator==(const Received&) const = default;
};

class Source : public Process {
public:
    explicit Source(Scheduler& scheduler) : Process{scheduler, "source", 1} {}

    Output<int> output;

private:
    void main() override {
        for (int i = 1;; ++i) {
            wait(3 + i % 7);
            output.push(i);
        }
    }
};

class Sink : public Process {
public:
    Sink(Scheduler& scheduler, std::vector<Received>& trace)
        : Process{scheduler, "sink", 1}, trace_{trace} {}

    Input<int> input;

private:
    void main() override {
        for (;;) {
            const int value = input.pop();
            trace_.push_back({value, now()});
            wait(5);
        }
    }

    std::vector<Received>& trace_;
};

// Defined only here, to prove a machine can gain a device without changing any existing code.
class Doubler : public Process {
public:
    explicit Doubler(Scheduler& scheduler) : Process{scheduler, "doubler", 2} {}

    Input<int> input;
    Output<int> output;

private:
    void main() override {
        for (;;) {
            const int value = input.pop();
            wait(1);
            output.push(value * 2);
        }
    }
};

Machine make_direct_machine(std::vector<Received>& trace) {
    MachineBuilder m;
    auto& source = m.add<Source>();
    auto& sink = m.add<Sink>(trace);

    m.connect(source.output, sink.input, "source.output", 4);
    return m.build();
}

Machine make_doubling_machine(std::vector<Received>& trace) {
    MachineBuilder m;
    auto& source = m.add<Source>();
    auto& doubler = m.add<Doubler>();
    auto& sink = m.add<Sink>(trace);

    m.connect(source.output, doubler.input, "doubler.input", 4);
    m.connect(doubler.output, sink.input, "sink.input", 4);
    return m.build();
}

} // namespace

TEST_CASE("a machine moves data through connected ports") {
    std::vector<Received> trace;
    Machine machine = make_direct_machine(trace);

    machine.run_until(100);

    REQUIRE(trace.size() >= 2);
    CHECK(trace[0].value == 1);
    CHECK(trace[1].value == 2);
}

TEST_CASE("the same machine gives the same trace on every run") {
    const auto run = [] {
        std::vector<Received> trace;
        Machine machine = make_doubling_machine(trace);
        machine.run_until(100'000);
        return trace;
    };

    const auto first = run();

    CHECK(first.size() > 1000);
    CHECK(first == run());
}

TEST_CASE("a new device can join a machine without changing other devices") {
    std::vector<Received> trace;
    Machine machine = make_doubling_machine(trace);

    machine.run_until(1000);

    REQUIRE(trace.size() >= 3);
    CHECK(trace[0].value == 2);
    CHECK(trace[1].value == 4);
    CHECK(trace[2].value == 6);
}

TEST_CASE("a machine can be moved while running") {
    std::vector<Received> trace;
    Machine first = make_direct_machine(trace);
    first.run_until(100);
    const auto size_before_move = trace.size();

    Machine second = std::move(first);
    second.run_until(1000);

    CHECK(trace.size() > size_before_move);
}

TEST_CASE("a machine stops its devices when destroyed") {
    auto resource = std::make_shared<int>(1);

    class Holder : public Process {
    public:
        Holder(Scheduler& scheduler, std::shared_ptr<int> held)
            : Process{scheduler, "holder", 1}, held_{std::move(held)} {}

    private:
        void main() override {
            auto local = held_;
            for (;;) {
                wait(1);
            }
        }

        std::shared_ptr<int> held_;
    };

    {
        MachineBuilder m;
        m.add<Holder>(resource);
        Machine machine = m.build();
        machine.run_until(10);
        CHECK(resource.use_count() == 3);
    }

    CHECK(resource.use_count() == 1);
}

TEST_CASE("an unbuilt machine stops its devices too") {
    std::vector<Received> trace;
    MachineBuilder m;
    m.add<Source>();
    m.add<Sink>(trace);
}

TEST_CASE("a deadlocked machine reports its channels") {
    using Catch::Matchers::ContainsSubstring;

    // The sink waits on a device that finishes without sending anything.
    class Idle : public Process {
    public:
        explicit Idle(Scheduler& scheduler) : Process{scheduler, "idle", 1} {}

        Output<int> output;

    private:
        void main() override {}
    };

    std::vector<Received> trace;
    MachineBuilder m;
    auto& idle = m.add<Idle>();
    auto& sink = m.add<Sink>(trace);
    m.connect(idle.output, sink.input, "sink.input", 1);
    Machine machine = m.build();

    CHECK_THROWS_WITH(machine.run_until(100), ContainsSubstring("blocked on sink.input"));
}
