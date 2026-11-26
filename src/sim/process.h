#pragma once

#include "common/types.h"
#include "sim/fiber.h"

#include <algorithm>
#include <memory>
#include <string>
#include <string_view>

template <class T> class Channel;
class Scheduler;

// An independently running part of the machine. Derive from this and write main() as if it had a
// thread of its own. Call Scheduler::stop() before destroying a process, because unwinding main()
// can touch members of the derived class.
class Process {
public:
    Process(Scheduler& scheduler, std::string name, Tick ticks_per_cycle);
    virtual ~Process();

    Process(const Process&) = delete;
    Process& operator=(const Process&) = delete;

    Tick now() const { return now_; }
    std::string_view name() const { return name_; }
    bool finished() const { return !fiber_ || fiber_->finished(); }
    bool blocked() const { return !blocked_on_.empty(); }
    std::string_view blocked_on() const { return blocked_on_; }

    // Whether this process has stopped at a point where its stack holds nothing that matters, so
    // that a saved state can resume it by starting main() again.
    bool parked() const { return parked_; }

protected:
    virtual void main() = 0;

    // Called while this process runs, when something it did scheduled an event before its time
    // limit, which has moved the limit there: a process that runs ahead in a budget of its own,
    // as the EE's and the IOP's engines do, must take the nearer limit into it, or it would run
    // past the event as far as the run happened to reach, which can depend on the host.
    virtual void limit_lowered() {}

    // Spends simulated time in this process's own cycles, yielding at the time limit.
    void wait(u64 cycles) {
        now_ += cycles * ticks_per_cycle_;
        if (cycles != 0 && now_ >= deadline_) {
            fiber_->suspend();
        }
    }

    // Like wait(), for the point at the top of main()'s loop.
    void wait_parked(u64 cycles) {
        parked_ = true;
        wait(cycles);
        parked_ = false;
    }

    // Like wait_parked(), for a process that has nothing to do until something happens, as in an
    // idle loop. It stays idle until an event fires in its domain, or until it's a slice ahead of
    // another process there, however many times its domain's run stops in between. So where a run
    // stops, which can depend on the host, never changes what it does.
    //
    // A loop that polls another domain can't hear of a change there, so it looks again at
    // `look_again`, a time worked out from when it read, never from where the run stopped.
    void wait_idle(u64 cycles, Tick look_again = never_look_again);
    static constexpr Tick never_look_again = ~Tick{0};

    // How many times this process's domain has read another's, and when it last did, to tell a
    // loop that polls one.
    u64 remote_reads() const;
    Tick last_remote_read() const;

    // How many of this process's cycles remain before it must yield, which is always at least one.
    u64 cycles_until_limit() const {
        return deadline_ > now_ ? (deadline_ - now_ + ticks_per_cycle_ - 1) / ticks_per_cycle_ : 1;
    }

    // How many cycles past its limit this process may run, to finish what it's doing, without
    // changing anything: none, unless only the run's target set the limit, which can depend on
    // the host. Then nothing is due before the next event, the slice's end or a message, which
    // may be up to Clock::set_leader_pass() later. A process that ends its run at a point of its
    // own past the target, rather than at the target, then stops where it would in any run.
    // The limit and the pass together are what a run whose limit was the later one would have,
    // counted from now as the limit is: worked out apart, each rounded, a stop between cycles
    // could lose one, and with it cut a block where no other run would.
    u64 cycles_may_pass() const {
        if (hard_deadline_ <= deadline_) {
            return 0;
        }
        const u64 total = hard_deadline_ > now_
                              ? (hard_deadline_ - now_ + ticks_per_cycle_ - 1) / ticks_per_cycle_
                              : 0;
        const u64 limit = cycles_until_limit();
        return total > limit ? total - limit : 0;
    }

    // Lets `other` catch up to this process's time. `other` may already be ahead, so both sides
    // of any shared state must call this before touching it, for writes as well as reads.
    void sync(const Process& other);

private:
    friend class Scheduler;
    friend class Clock;
    template <class T> friend class Channel;

    void run_until(Tick deadline, Tick hard_deadline);
    void stop() { fiber_.reset(); }

    // Suspends until wake(). `reason` must outlive the wait, and appears in deadlock reports.
    void block(std::string_view reason);
    void wake(Tick time);
    void advance_to(Tick time) { now_ = std::max(now_, time); }

    Scheduler& scheduler_;
    std::string name_;
    Tick ticks_per_cycle_;
    Tick now_ = 0;
    Tick deadline_ = 0;
    Tick hard_deadline_ = 0; // Where it must stop, past `deadline_` when only a target set that
    std::string_view blocked_on_;
    bool parked_ = true;
    unsigned float_mode_; // The host float mode it left off in, which its thread can't keep
    bool idle_ = false;
    bool resume_idle_ = false; // Reached another process's slice while idle
    u64 idle_since_ = 0;       // The domain's count of happenings when it went idle
    Tick idle_until_ = 0;      // When it looks again regardless
    std::unique_ptr<Fiber> fiber_;
};
