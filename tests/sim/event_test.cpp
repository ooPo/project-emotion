#include "sim/channel.h"
#include "sim/process.h"
#include "sim/scheduler.h"

#include <catch2/catch_test_macros.hpp>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace {

class Counter : public Process {
public:
    explicit Counter(Scheduler& scheduler) : Process{scheduler, "counter", 1} {}

private:
    void main() override {
        for (;;) {
            wait(1);
        }
    }
};

struct Stopper {
    Scheduler& scheduler;
    ~Stopper() { scheduler.stop(); }
};

} // namespace

TEST_CASE("events fire in time order, then in scheduling order") {
    Scheduler scheduler;
    std::string fired;

    scheduler.schedule(20, [&] { fired += 'c'; });
    scheduler.schedule(10, [&] { fired += 'a'; });
    scheduler.schedule(10, [&] { fired += 'b'; });

    scheduler.run_until(100);

    CHECK(fired == "abc");
}

TEST_CASE("an event at the target waits for the next run") {
    Scheduler scheduler;
    bool fired = false;

    scheduler.schedule(10, [&] { fired = true; });

    scheduler.run_until(10);
    CHECK_FALSE(fired);

    scheduler.run_until(11);
    CHECK(fired);
}

TEST_CASE("a cancelled event doesn't fire") {
    Scheduler scheduler;
    bool fired = false;

    const EventId id = scheduler.schedule(10, [&] { fired = true; });

    CHECK(scheduler.cancel(id));
    CHECK_FALSE(scheduler.cancel(id));

    scheduler.run_until(100);
    CHECK_FALSE(fired);
}

TEST_CASE("an event can schedule the next one") {
    Scheduler scheduler;
    std::vector<Tick> fired_at;

    std::function<void()> tick = [&] {
        fired_at.push_back(scheduler.now());
        if (fired_at.size() < 3) {
            scheduler.schedule(scheduler.now() + 10, [&] { tick(); });
        }
    };
    scheduler.schedule(10, [&] { tick(); });

    scheduler.run_until(100);

    CHECK(fired_at == std::vector<Tick>{10, 20, 30});
}

TEST_CASE("a process stops at the next event, whatever the slice") {
    Scheduler scheduler{1'000'000};
    Counter counter{scheduler};
    Stopper stopper{scheduler};
    Tick seen_at = 0;

    scheduler.schedule(5, [&] { seen_at = counter.now(); });

    scheduler.run_until(100);

    CHECK(seen_at == 5);
}

TEST_CASE("an event scheduled by a running process stops it in time") {
    class Planner : public Process {
    public:
        explicit Planner(Scheduler& scheduler)
            : Process{scheduler, "planner", 1}, scheduler_{scheduler} {}

        Tick seen_at = 0;

    private:
        void main() override {
            scheduler_.schedule(now() + 5, [this] { seen_at = now(); });
            for (;;) {
                wait(1);
            }
        }

        Scheduler& scheduler_;
    };

    Scheduler scheduler{1'000'000};
    Planner planner{scheduler};
    Stopper stopper{scheduler};

    scheduler.run_until(100);

    CHECK(planner.seen_at == 5);
}

TEST_CASE("an event can wake a blocked process") {
    class Reader : public Process {
    public:
        Reader(Scheduler& scheduler, Channel<int>& input)
            : Process{scheduler, "reader", 1}, input_{input} {}

        int received = 0;
        Tick received_at = 0;

    private:
        void main() override {
            received = input_.pop();
            received_at = now();
        }

        Channel<int>& input_;
    };

    Scheduler scheduler;
    Channel<int> channel{scheduler, "channel", 1};
    Reader reader{scheduler, channel};
    Stopper stopper{scheduler};

    scheduler.schedule(50, [&] { channel.try_push(9); });

    scheduler.run_until(100);

    CHECK(reader.received == 9);
    CHECK(reader.received_at == 50);
}

TEST_CASE("a pending event past the target isn't a deadlock") {
    class Reader : public Process {
    public:
        Reader(Scheduler& scheduler, Channel<int>& input)
            : Process{scheduler, "reader", 1}, input_{input} {}

    private:
        void main() override { input_.pop(); }

        Channel<int>& input_;
    };

    Scheduler scheduler;
    Channel<int> channel{scheduler, "channel", 1};
    Reader reader{scheduler, channel};
    Stopper stopper{scheduler};

    scheduler.schedule(500, [&] { channel.try_push(1); });

    CHECK_NOTHROW(scheduler.run_until(100));
    CHECK(reader.blocked());

    scheduler.run_until(1000);
    CHECK(reader.finished());
}
