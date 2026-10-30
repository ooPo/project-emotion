#include "sim/fiber.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers.hpp>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

// Touches the stack on the way down, so a bad switch or restored frame shows up in the result.
int suspend_at_depth(Fiber& fiber, int depth) {
    volatile int here = depth;
    if (depth == 0) {
        fiber.suspend();
        return here;
    }
    return here + suspend_at_depth(fiber, depth - 1);
}

} // namespace

TEST_CASE("a fiber runs between suspensions") {
    std::vector<std::string> trace;
    std::unique_ptr<Fiber> fiber;

    fiber = std::make_unique<Fiber>([&] {
        trace.push_back("first");
        fiber->suspend();
        trace.push_back("second");
    });

    CHECK(trace.empty());

    fiber->resume();
    CHECK(trace == std::vector<std::string>{"first"});
    CHECK_FALSE(fiber->finished());

    fiber->resume();
    CHECK(trace == std::vector<std::string>{"first", "second"});
    CHECK(fiber->finished());
}

TEST_CASE("a fiber can suspend deep in a call stack") {
    int result = 0;
    std::unique_ptr<Fiber> fiber;

    fiber = std::make_unique<Fiber>([&] { result = suspend_at_depth(*fiber, 1000); });

    fiber->resume();
    CHECK(result == 0);
    CHECK_FALSE(fiber->finished());

    fiber->resume();
    CHECK(result == 500500);
    CHECK(fiber->finished());
}

TEST_CASE("fibers interleave") {
    std::string trace;
    std::unique_ptr<Fiber> a;
    std::unique_ptr<Fiber> b;

    a = std::make_unique<Fiber>([&] {
        for (int i = 0; i < 3; ++i) {
            trace += 'a';
            a->suspend();
        }
    });
    b = std::make_unique<Fiber>([&] {
        for (int i = 0; i < 3; ++i) {
            trace += 'b';
            b->suspend();
        }
    });

    for (int i = 0; i < 3; ++i) {
        a->resume();
        b->resume();
    }

    CHECK(trace == "ababab");
}

TEST_CASE("an exception from the body reaches resume") {
    Fiber fiber{[] { throw std::runtime_error{"bad instruction"}; }};

    CHECK_THROWS_WITH(fiber.resume(), "bad instruction");
    CHECK(fiber.finished());
}

TEST_CASE("a body can handle its own exceptions") {
    bool handled = false;
    Fiber fiber{[&] {
        try {
            throw std::runtime_error{"local"};
        } catch (const std::runtime_error&) {
            handled = true;
        }
    }};

    fiber.resume();

    CHECK(handled);
    CHECK(fiber.finished());
}

TEST_CASE("destroying an unstarted fiber never runs its body") {
    bool ran = false;

    {
        Fiber fiber{[&] { ran = true; }};
    }

    CHECK_FALSE(ran);
}

TEST_CASE("destroying a suspended fiber unwinds its stack") {
    auto resource = std::make_shared<int>(1);
    bool reached_end = false;

    {
        std::unique_ptr<Fiber> fiber;
        fiber = std::make_unique<Fiber>([&, held = resource]() mutable {
            auto local = std::move(held);
            fiber->suspend();
            reached_end = true;
        });

        fiber->resume();
        CHECK(resource.use_count() == 2);
    }

    CHECK(resource.use_count() == 1);
    CHECK_FALSE(reached_end);
}

TEST_CASE("destroying a finished fiber is safe") {
    Fiber fiber{[] {}};

    fiber.resume();

    CHECK(fiber.finished());
}
