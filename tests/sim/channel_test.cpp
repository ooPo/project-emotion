#include "sim/channel.h"
#include "sim/process.h"
#include "sim/scheduler.h"

#include <array>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <functional>
#include <utility>
#include <vector>

namespace {

class Script : public Process {
public:
    using Body = std::function<void(Script&)>;

    Script(Scheduler& scheduler, std::string name, Body body)
        : Process{scheduler, std::move(name), 1}, body_{std::move(body)} {}

    using Process::wait;

private:
    void main() override { body_(*this); }

    Body body_;
};

struct Stopper {
    Scheduler& scheduler;
    ~Stopper() { scheduler.stop(); }
};

struct Received {
    int value;
    Tick time;

    bool operator==(const Received&) const = default;
};

} // namespace

TEST_CASE("a channel delivers items in order") {
    Scheduler scheduler;
    Channel<int> channel{scheduler, "channel", 4};
    std::vector<int> received;

    Script producer{scheduler, "producer", [&](Script&) {
                        for (int i = 0; i < 3; ++i) {
                            channel.push(i);
                        }
                    }};
    Script consumer{scheduler, "consumer", [&](Script&) {
                        for (int i = 0; i < 3; ++i) {
                            received.push_back(channel.pop());
                        }
                    }};
    Stopper stopper{scheduler};

    scheduler.run_until(100);

    CHECK(received == std::vector{0, 1, 2});
}

TEST_CASE("a reader never sees an item before it was sent") {
    Scheduler scheduler;
    Channel<int> channel{scheduler, "channel", 4};
    Tick received_at = 0;

    Script producer{scheduler, "producer", [&](Script& self) {
                        self.wait(100);
                        channel.push(1);
                    }};
    Script consumer{scheduler, "consumer", [&](Script& self) {
                        self.wait(10);
                        channel.pop();
                        received_at = self.now();
                    }};
    Stopper stopper{scheduler};

    scheduler.run_until(1000);

    CHECK(received_at == 100);
}

TEST_CASE("a full channel blocks the writer until the reader drains it") {
    // The reader starts alone, so this also checks that waking the writer bounds its lead.
    Scheduler scheduler{10};
    Channel<int> channel{scheduler, "channel", 2};
    std::vector<Tick> pushed_at;

    Script producer{scheduler, "producer", [&](Script& self) {
                        for (int i = 0; i < 4; ++i) {
                            channel.push(i);
                            pushed_at.push_back(self.now());
                        }
                    }};
    Script consumer{scheduler, "consumer", [&](Script& self) {
                        for (int i = 0; i < 4; ++i) {
                            self.wait(100);
                            channel.pop();
                        }
                    }};
    Stopper stopper{scheduler};

    scheduler.run_until(1000);

    CHECK(pushed_at == std::vector<Tick>{0, 0, 100, 200});
}

TEST_CASE("try_push and try_pop report a channel's limits") {
    Scheduler scheduler;
    Channel<int> channel{scheduler, "channel", 1};

    CHECK(channel.try_pop() == std::nullopt);
    CHECK(channel.try_push(7));
    CHECK(channel.full());
    CHECK_FALSE(channel.try_push(8));
    CHECK(channel.try_pop() == 7);
    CHECK(channel.empty());
}

TEST_CASE("a bulk push accepts what fits") {
    Scheduler scheduler;
    Channel<int> channel{scheduler, "channel", 3};
    const std::array<int, 5> values{1, 2, 3, 4, 5};

    CHECK(channel.try_push(std::span<const int>{values}) == 3);
    CHECK(channel.full());
    CHECK(channel.try_pop() == 1);
}

TEST_CASE("a data callback runs after each push") {
    Scheduler scheduler;
    Channel<int> channel{scheduler, "channel", 2};
    std::size_t seen = 0;
    channel.set_on_data([&] { seen = channel.size(); });

    channel.try_push(1);
    CHECK(seen == 1);

    channel.try_push(2);
    CHECK(seen == 2);
}

TEST_CASE("the ring wraps around") {
    Scheduler scheduler;
    Channel<int> channel{scheduler, "channel", 2};

    for (int i = 0; i < 10; ++i) {
        CHECK(channel.try_push(i));
        CHECK(channel.try_pop() == i);
    }
}

TEST_CASE("channels carry quadwords") {
    Scheduler scheduler;
    Channel<u128> channel{scheduler, "gif", 16};
    u128 sent{};
    sent.dwords = {1, 2};

    CHECK(channel.try_push(sent));

    const auto received = channel.try_pop();
    REQUIRE(received.has_value());
    CHECK(received->dwords[1] == 2);
}

TEST_CASE("a producer and consumer give the same trace on every run") {
    const auto run = [] {
        Scheduler scheduler;
        Channel<int> channel{scheduler, "channel", 8};
        std::vector<Received> trace;

        Script producer{scheduler, "producer", [&](Script& self) {
                            for (int i = 0;; ++i) {
                                self.wait(3 + i % 7);
                                channel.push(i);
                            }
                        }};
        Script consumer{scheduler, "consumer", [&](Script& self) {
                            for (;;) {
                                const int value = channel.pop();
                                trace.push_back({value, self.now()});
                                self.wait(5 + value % 11);
                            }
                        }};
        Stopper stopper{scheduler};

        scheduler.run_until(100'000);
        return trace;
    };

    const auto first = run();

    CHECK(first.size() > 1000);
    CHECK(first == run());
}

TEST_CASE("a deadlock names what each process is waiting for") {
    using Catch::Matchers::ContainsSubstring;

    Scheduler scheduler;
    Channel<int> vif_input{scheduler, "vif1.input", 1};
    Channel<int> gif_input{scheduler, "gif.path2", 1};

    Script vif{scheduler, "vif1", [&](Script& self) {
                   self.wait(5);
                   vif_input.pop();
               }};
    Script gif{scheduler, "gif", [&](Script&) { gif_input.pop(); }};
    Stopper stopper{scheduler};

    CHECK_THROWS_WITH(scheduler.run_until(100), ContainsSubstring("vif1 at tick 5") &&
                                                    ContainsSubstring("blocked on vif1.input") &&
                                                    ContainsSubstring("blocked on gif.path2"));
}

TEST_CASE("a blocked process doesn't hold up the others") {
    Scheduler scheduler;
    Channel<int> channel{scheduler, "channel", 1};

    Script idle{scheduler, "idle", [&](Script&) { channel.pop(); }};
    Script busy{scheduler, "busy", [&](Script& self) {
                    for (;;) {
                        self.wait(1);
                    }
                }};
    Stopper stopper{scheduler};

    scheduler.run_until(1000);

    CHECK(busy.now() >= 1000);
    CHECK(idle.blocked());
    CHECK(idle.now() == 0);
}

TEST_CASE("a channel tells a remote writer what was taken, in batches") {
    Scheduler scheduler;
    Channel<int> channel{scheduler, "channel", 16}; // Batches of two
    std::vector<std::size_t> told;
    channel.set_on_taken([&](std::size_t count) { told.push_back(count); });

    for (int i = 0; i < 5; ++i) {
        REQUIRE(channel.try_push_remote(i, false));
    }
    REQUIRE(channel.try_push(5)); // A local writer's, which nobody needs telling of

    channel.try_pop();
    CHECK(told.empty());
    channel.try_pop();
    CHECK(told == std::vector<std::size_t>{2});
    channel.try_pop();
    channel.try_pop();
    channel.try_pop();
    CHECK(told == std::vector<std::size_t>{2, 2});
    channel.try_pop(); // Empty now, with one remote item untold till the next
    CHECK(told == std::vector<std::size_t>{2, 2});
    REQUIRE(channel.try_push_remote(6, false));
    channel.try_pop();
    CHECK(told == std::vector<std::size_t>{2, 2, 2});
}

TEST_CASE("a channel's quiet remote pushes tell their reader once, when told to") {
    Scheduler scheduler;
    Channel<int> channel{scheduler, "channel", 4};
    int heard = 0;
    channel.set_on_data([&] { ++heard; });
    std::vector<std::size_t> told;
    channel.set_on_taken([&](std::size_t count) { told.push_back(count); });

    REQUIRE(channel.try_push_remote_quietly(1, false));
    REQUIRE(channel.try_push_remote_quietly(2, true));
    CHECK(heard == 0);
    channel.tell_pushed();
    CHECK(heard == 1);

    // They wrap around the ring, keep their marks, and count as remote when taken.
    CHECK(channel.try_pop() == 1);
    REQUIRE(channel.try_push_remote_quietly(3, false));
    REQUIRE(channel.try_push_remote_quietly(4, false));
    REQUIRE(channel.try_push_remote_quietly(5, false));
    CHECK(!channel.try_push_remote_quietly(6, false)); // Full
    CHECK(channel.front_marked());
    std::vector<int> out;
    while (const auto value = channel.try_pop()) {
        out.push_back(*value);
    }
    CHECK(out == std::vector<int>{2, 3, 4, 5});
    CHECK(!told.empty());
}

TEST_CASE("a channel keeps each item's mark") {
    Scheduler scheduler;
    Channel<int> from{scheduler, "from", 4};
    Channel<int> to{scheduler, "to", 4};

    REQUIRE(from.try_push(1));
    REQUIRE(from.try_push_marked(2));
    CHECK(!from.front_marked());
    CHECK(from.newest_marked());
    REQUIRE(from.move_into(to) == 2);

    CHECK(!to.front_marked());
    CHECK(to.try_pop() == 1);
    CHECK(to.front_marked());
    CHECK(to.try_pop() == 2);
    CHECK(!to.front_marked());
}

// A run pushed or popped at once is what the items one by one are: the same items, in order,
// and for items from another domain's writer, the same words of what's been taken, at the
// same counts.
TEST_CASE("a run pushed or popped leaves what its items one by one do") {
    struct Outcome {
        std::vector<int> popped;
        std::vector<std::size_t> told;
        int rooms = 0;
        bool operator==(const Outcome& other) const {
            return popped == other.popped && told == other.told;
        }
    };
    const auto run = [](bool in_runs, int from_another_domain) {
        Scheduler scheduler;
        Channel<int> channel{scheduler, "pipe", 16};
        Outcome outcome;
        channel.set_on_taken([&](std::size_t count) { outcome.told.push_back(count); });
        channel.set_on_room([&] { ++outcome.rooms; });
        int next = 0;
        // Fill and drain it several times over, in pieces of 1 to 7.
        for (int round = 0; round < 40; ++round) {
            const std::size_t pushed = 1 + static_cast<std::size_t>(round * 5 % 7);
            if (in_runs && from_another_domain == 0 && pushed <= channel.room()) {
                std::array<int, 8> values;
                for (std::size_t i = 0; i < pushed; ++i) {
                    values[i] = next++;
                }
                channel.push_run(std::span<const int>{values.data(), pushed});
            } else {
                for (std::size_t i = 0; i < pushed && !channel.full(); ++i) {
                    // Every third from the other domain, or all, or none.
                    const bool remote =
                        from_another_domain == 2 || (from_another_domain == 1 && next % 3 == 0);
                    if (remote) {
                        channel.try_push_remote(next++, false);
                    } else {
                        channel.try_push(next++);
                    }
                }
            }
            const std::size_t wanted = 1 + static_cast<std::size_t>(round * 3 % 6);
            if (in_runs) {
                std::array<int, 8> taken;
                const std::size_t count = channel.pop_run(taken.data(), wanted);
                outcome.popped.insert(outcome.popped.end(), taken.begin(), taken.begin() + count);
            } else {
                for (std::size_t i = 0; i < wanted && !channel.empty(); ++i) {
                    outcome.popped.push_back(*channel.try_pop());
                }
            }
        }
        return outcome;
    };

    for (const int from_another_domain : {0, 1, 2}) {
        CAPTURE(from_another_domain);
        const Outcome one_by_one = run(false, from_another_domain);
        const Outcome in_runs = run(true, from_another_domain);
        CHECK(in_runs == one_by_one);
        CHECK(one_by_one.popped.size() > 60);
        CHECK(in_runs.rooms > 0);
        CHECK(in_runs.rooms < one_by_one.rooms); // Told of room once a run
    }
    CHECK(run(false, 2).told.size() > 10); // Words of what was taken did go
}
