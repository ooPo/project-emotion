#include "sim/fiber.h"

#include <boost/context/protected_fixedsize_stack.hpp>
#include <cassert>
#include <memory>
#include <utility>

#if defined(__SANITIZE_ADDRESS__)
#include <sanitizer/common_interface_defs.h>
#endif
#if defined(__SANITIZE_THREAD__)
#include <sanitizer/tsan_interface.h>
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

// The thread sanitizer keeps a context for each stack, and is told of each switch just before it.
void* this_context() {
#if defined(__SANITIZE_THREAD__)
    return __tsan_get_current_fiber();
#else
    return nullptr;
#endif
}

void* new_context() {
#if defined(__SANITIZE_THREAD__)
    return __tsan_create_fiber(0);
#else
    return nullptr;
#endif
}

void delete_context([[maybe_unused]] void* context) {
#if defined(__SANITIZE_THREAD__)
    __tsan_destroy_fiber(context);
#endif
}

// Inline always: the sanitizer notes each function's entry and exit against the context it's in,
// and a function that changed contexts would leave on one it never entered.
[[gnu::always_inline]] inline void enter_context([[maybe_unused]] void* context) {
#if defined(__SANITIZE_THREAD__)
    __tsan_switch_to_fiber(context, 0);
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
            [this](boost::context::fiber&& caller) { return run(std::move(caller)); }},
      context_{new_context()} {}

Fiber::~Fiber() {
    if (!finished_) {
        cancelled_ = true;
        switch_in();
    }
    delete_context(context_);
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
    enter_context(caller_context_);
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
    caller_context_ = this_context();
    enter_context(context_);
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
    enter_context(caller_context_);
    return std::move(caller_);
}
