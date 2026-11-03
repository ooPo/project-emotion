#include "sim/process.h"
#include "sim/scheduler.h"

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers.hpp>
#include <functional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {

struct Step {
    std::string name;
    Tick time;

    bool operator==(const Step&) const = default;
};

using Trace = std::vector<Step>;

// Records its time and spends one cycle, forever.
class Stepper : public Process {
public:
    Stepper(Scheduler& scheduler, std::string name, Tick ticks_per_cycle, Trace& trace)
        : Process{scheduler, std::move(name), ticks_per_cycle}, trace_{trace} {}

private:
    void main() override {
        for (;;) {
            trace_.push_back({std::string{name()}, now()});
            wait(1);
        }
    }

    Trace& trace_;
};

// A process whose body is supplied by the test.
class Script : public Process {
public:
    using Body = std::function<void(Script&)>;

    Script(Scheduler& scheduler, Tick ticks_per_cycle, Body body)
        : Process{scheduler, "script", ticks_per_cycle}, body_{std::move(body)} {}

    using Process::sync;
    using Process::wait;

private:
    void main() override { body_(*this); }

    Body body_;
};

// Stops the scheduler on the way out of a test, before the processes are destroyed.
struct Stopper {
    Scheduler& scheduler;
    ~Stopper() { scheduler.stop(); }
};

} // namespace

TEST_CASE("the process furthest behind runs first") {
    Scheduler scheduler{0};
    Trace trace;
    Stepper fast{scheduler, "fast", 1, trace};
    Stepper slow{scheduler, "slow", 3, trace};
    Stopper stopper{scheduler};

    scheduler.run_until(7);

    CHECK(trace == Trace{{"fast", 0},
                         {"slow", 0},
                         {"fast", 1},
                         {"fast", 2},
                         {"fast", 3},
                         {"slow", 3},
                         {"fast", 4},
                         {"fast", 5},
                         {"fast", 6},
                         {"slow", 6}});
}

TEST_CASE("a run can continue where the last one stopped") {
    Scheduler scheduler{0};
    Trace trace;
    Stepper stepper{scheduler, "stepper", 2, trace};
    Stopper stopper{scheduler};

    scheduler.run_until(4);
    CHECK(trace == Trace{{"stepper", 0}, {"stepper", 2}});
    CHECK(stepper.now() == 4);

    scheduler.run_until(6);
    CHECK(trace == Trace{{"stepper", 0}, {"stepper", 2}, {"stepper", 4}});
}

TEST_CASE("identical runs give identical traces") {
    const auto run = [] {
        Scheduler scheduler;
        Trace trace;
        Stepper ee{scheduler, "ee", ticks_per_ee_cycle, trace};
        Stepper bus{scheduler, "bus", ticks_per_bus_cycle, trace};
        Stepper iop{scheduler, "iop", ticks_per_iop_cycle, trace};
        Stopper stopper{scheduler};

        scheduler.run_until(10'000 * ticks_per_ee_cycle);
        return trace;
    };

    CHECK(run() == run());
}

TEST_CASE("the slice limits how far processes drift apart") {
    constexpr Tick slice = 10;

    Scheduler scheduler{slice};
    Tick drift = 0;
    Script* other = nullptr;

    Script a{scheduler, 1, [&](Script& self) {
                 for (;;) {
                     drift = std::max(drift, self.now() - std::min(self.now(), other->now()));
                     self.wait(1);
                 }
             }};
    Script b{scheduler, 1, [&](Script& self) {
                 for (;;) {
                     self.wait(1);
                 }
             }};
    other = &b;
    Stopper stopper{scheduler};

    scheduler.run_until(1000);

    CHECK(drift > 0);
    CHECK(drift <= slice);
}

TEST_CASE("syncing both sides orders shared state by guest time") {
    Scheduler scheduler;
    int shared = 0;
    int seen_before_write = -1;
    int seen_after_write = -1;
    Script* reader_process = nullptr;

    Script writer{scheduler, 1, [&](Script& self) {
                      self.wait(10);
                      self.sync(*reader_process);
                      shared = 1;
                      self.wait(1000);
                  }};
    Script reader{scheduler, 1, [&](Script& self) {
                      self.wait(5);
                      self.sync(writer);
                      seen_before_write = shared;
                      self.wait(5000);
                      self.sync(writer);
                      seen_after_write = shared;
                  }};
    reader_process = &reader;
    Stopper stopper{scheduler};

    scheduler.run_until(10'000);

    CHECK(seen_before_write == 0);
    CHECK(seen_after_write == 1);
}

TEST_CASE("sync doesn't wait for a finished process") {
    Scheduler scheduler;
    bool done = false;

    Script quick{scheduler, 1, [](Script& self) { self.wait(1); }};
    Script waiter{scheduler, 1, [&](Script& self) {
                      self.wait(1000);
                      self.sync(quick);
                      done = true;
                  }};
    Stopper stopper{scheduler};

    scheduler.run_until(2000);

    CHECK(done);
}

TEST_CASE("a finished process is skipped") {
    Scheduler scheduler;
    Trace trace;
    Script brief{scheduler, 1, [](Script&) {}};
    Stepper stepper{scheduler, "stepper", 1000, trace};
    Stopper stopper{scheduler};

    scheduler.run_until(2000);

    CHECK(brief.finished());
    CHECK(trace.size() == 2);
}

TEST_CASE("an exception from a process ends the run") {
    Scheduler scheduler;
    Script failing{scheduler, 1, [](Script& self) {
                       self.wait(1);
                       throw std::runtime_error{"bad opcode"};
                   }};
    Stopper stopper{scheduler};

    CHECK_THROWS_WITH(scheduler.run_until(1000), "bad opcode");
}

TEST_CASE("stop unwinds suspended and unstarted processes") {
    auto resource = std::make_shared<int>(1);

    {
        Scheduler scheduler{0};
        Script holder{scheduler, 1, [resource](Script& self) {
                          auto local = resource;
                          for (;;) {
                              self.wait(1);
                          }
                      }};
        Script unstarted{scheduler, 1000, [](Script&) {}};
        Stopper stopper{scheduler};

        scheduler.run_until(1);

        CHECK(resource.use_count() == 3);
        CHECK(unstarted.now() == 0);
    }

    CHECK(resource.use_count() == 1);
}

namespace {

// Works for a few cycles, then has nothing to do until something happens.
class Idler : public Process {
public:
    explicit Idler(Scheduler& scheduler) : Process{scheduler, "idler", 1} {}

    std::vector<Tick> ran_at;

private:
    void main() override {
        for (;;) {
            ran_at.push_back(now());
            wait(3);
            wait_idle(1);
        }
    }
};

std::vector<Tick> idle_times(Tick step) {
    Scheduler scheduler;
    Idler idler{scheduler};
    for (Tick at = 100; at <= 1000; at += 250) {
        scheduler.schedule(at, [] {});
    }
    for (Tick target = step; target <= 1200; target += step) {
        scheduler.run_until(target);
    }
    scheduler.run_until(1200);
    scheduler.stop();
    return idler.ran_at;
}

} // namespace

TEST_CASE("an idle process wakes when something happens, wherever runs stop") {
    const std::vector<Tick> whole = idle_times(1200);

    const std::vector<Tick> expected = {0, 100, 350, 600, 850};
    CHECK(whole == expected);
    CHECK(idle_times(7) == whole);
    CHECK(idle_times(101) == whole);
}
