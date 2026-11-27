#pragma once

#include <boost/context/fiber.hpp>
#include <boost/context/stack_context.hpp>
#include <cstddef>
#include <exception>
#include <functional>

// A separate stack that runs until it chooses to suspend. A fiber stays on the OS thread that
// created it.
//
// Destroying an unfinished fiber unwinds its stack with a private exception, so any catch (...)
// in a body must rethrow. Bodies must not suspend inside a catch block or a destructor, because
// the C++ runtime's exception state isn't saved across switches.
class Fiber {
public:
    static constexpr std::size_t default_stack_size = 1024 * 1024;

    explicit Fiber(std::move_only_function<void()> body,
                   std::size_t stack_size = default_stack_size);
    ~Fiber();

    Fiber(const Fiber&) = delete;
    Fiber& operator=(const Fiber&) = delete;

    // Runs the body until it suspends or finishes, and rethrows any exception that escaped it.
    void resume();

    // Called from inside the body. Returns to the caller of resume().
    void suspend();

    bool finished() const { return finished_; }

private:
    boost::context::fiber run(boost::context::fiber&& caller);
    void switch_in();

    std::move_only_function<void()> body_;
    boost::context::stack_context stack_{};
    boost::context::fiber self_;
    boost::context::fiber caller_;
    std::exception_ptr error_;
    bool cancelled_ = false;
    bool finished_ = false;

    // The sanitizer needs to know which stack each switch lands on.
    const void* caller_stack_bottom_ = nullptr;
    std::size_t caller_stack_size_ = 0;
    void* fake_stack_ = nullptr;
    // The thread sanitizer's contexts for this stack and for the one that last switched in.
    void* context_ = nullptr;
    void* caller_context_ = nullptr;
};
