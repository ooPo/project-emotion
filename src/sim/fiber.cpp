#include "sim/fiber.h"

#include <boost/context/protected_fixedsize_stack.hpp>
#include <cassert>
#include <memory>
#include <utility>

#if defined(__SANITIZE_ADDRESS__)
#include <sanitizer/common_interface_defs.h>
#endif

namespace {

struct Cancelled {};

// Boost's fast context backend has no sanitizer support, so Fiber announces its own switches.
void begin_switch([[maybe_unused]] void** fake_stack, [[maybe_unused]] const void* stack_bottom,
                  [[maybe_unused]] std::size_t stack_size) {
#if defined(__SANITIZE_ADDRESS__)
    __sanitizer_start_switch_fiber(fake_stack, stack_bottom, stack_size);
#endif
}

void end_switch([[maybe_unused]] void* fake_stack, [[maybe_unused]] const void** old_stack_bottom,
                [[maybe_unused]] std::size_t* old_stack_size) {
#if defined(__SANITIZE_ADDRESS__)
    __sanitizer_finish_switch_fiber(fake_stack, old_stack_bottom, old_stack_size);
#endif
}

// Records where the stack was placed, which Boost otherwise keeps to itself.
class GuardedStack {
public:
    GuardedStack(std::size_t size, boost::context::stack_context& record)
        : allocator_{size}, record_{&record} {}

    boost::context::stack_context allocate() {
        *record_ = allocator_.allocate();
        return *record_;
    }

    void deallocate(boost::context::stack_context& stack) { allocator_.deallocate(stack); }

private:
    boost::context::protected_fixedsize_stack allocator_;
    boost::context::stack_context* record_;
};

} // namespace

Fiber::Fiber(std::move_only_function<void()> body, std::size_t stack_size)
    : body_{std::move(body)},
      self_{std::allocator_arg, GuardedStack{stack_size, stack_},
            [this](boost::context::fiber&& caller) { return run(std::move(caller)); }} {}

Fiber::~Fiber() {
    if (!finished_) {
        cancelled_ = true;
        switch_in();
    }
}

void Fiber::resume() {
    assert(!finished_);

    switch_in();

    if (error_) {
        std::rethrow_exception(std::exchange(error_, nullptr));
    }
}

void Fiber::suspend() {
    assert(!cancelled_);

    begin_switch(&fake_stack_, caller_stack_bottom_, caller_stack_size_);
    caller_ = std::move(caller_).resume();
    end_switch(fake_stack_, &caller_stack_bottom_, &caller_stack_size_);

    if (cancelled_) {
        throw Cancelled{};
    }
}

void Fiber::switch_in() {
    void* caller_fake_stack = nullptr;
    const void* stack_bottom = static_cast<const char*>(stack_.sp) - stack_.size;

    begin_switch(&caller_fake_stack, stack_bottom, stack_.size);
    self_ = std::move(self_).resume();
    end_switch(caller_fake_stack, nullptr, nullptr);
}

boost::context::fiber Fiber::run(boost::context::fiber&& caller) {
    caller_ = std::move(caller);
    end_switch(nullptr, &caller_stack_bottom_, &caller_stack_size_);

    if (!cancelled_) {
        try {
            body_();
        } catch (const Cancelled&) {
            // The fiber was destroyed while suspended, and its stack has now unwound.
        } catch (...) {
            error_ = std::current_exception();
        }
    }

    finished_ = true;

    // A null fake stack tells the sanitizer this stack won't be switched back to.
    begin_switch(nullptr, caller_stack_bottom_, caller_stack_size_);
    return std::move(caller_);
}
