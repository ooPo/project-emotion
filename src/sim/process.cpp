#include "sim/process.h"

#include "common/host_float.h"

#include "sim/scheduler.h"

#include <limits>

#include <cassert>
#include <utility>

Process::Process(Scheduler& scheduler, std::string name, Tick ticks_per_cycle)
    : scheduler_{scheduler}, name_{std::move(name)}, ticks_per_cycle_{ticks_per_cycle},
      float_mode_{host_float::standard_mode}, fiber_{std::make_unique<Fiber>([this] { main(); })} {
    scheduler.add(*this);
}

Process::~Process() {
    assert(finished() && "Scheduler::stop() must run before a process is destroyed");
}

void Process::sync(const Process& other) {
    while (other.now() < now() && !other.finished() && !other.blocked()) {
        fiber_->suspend();
    }
}

// A process runs in the host float mode it left off in, and whatever runs it gets its own back,
// since the mode belongs to the thread and a process can stop anywhere.
void Process::run_until(Tick deadline, Tick hard_deadline) {
    deadline_ = deadline;
    hard_deadline_ = std::max(deadline, hard_deadline);
    const unsigned outer = host_float::current();
    host_float::set(float_mode_);
    fiber_->resume();
    float_mode_ = host_float::current();
    host_float::set(outer);
}

void Process::wait_idle(u64 cycles, Tick look_again) {
    parked_ = true;
    idle_ = true;
    resume_idle_ = false;
    idle_since_ = scheduler_.happenings_;
    now_ += cycles * ticks_per_cycle_;
    idle_until_ = look_again;
    fiber_->suspend();
    parked_ = false;
}

u64 Process::remote_reads() const {
    return scheduler_.remote_reads();
}

Tick Process::last_remote_read() const {
    return scheduler_.last_remote_read();
}

void Process::block(std::string_view reason) {
    assert(!reason.empty());

    blocked_on_ = reason;
    fiber_->suspend();
}

void Process::wake(Tick time) {
    blocked_on_ = {};
    advance_to(time);
    scheduler_.on_wake(now_);
}
