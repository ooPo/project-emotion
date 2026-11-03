#include "sim/clock.h"

#include "sim/process.h"
#include "sim/scheduler.h"

#include <algorithm>
#include <cassert>
#include <stdexcept>

namespace {

// Waiting spins first, since a window takes only microseconds and waking a sleeping thread takes
// longer than that. Spinning for some windows' length before sleeping keeps a busy machine off
// the kernel, while one that's paused, such as between frames in a window, still sleeps.
constexpr int spins_before_sleeping = 1 << 14;

void relax() {
#if defined(__x86_64__) || defined(__i386__)
    __builtin_ia32_pause();
#endif
}

template <class T, class Predicate> void wait_for(std::atomic<T>& value, Predicate done) {
    for (int i = 0; i < spins_before_sleeping; ++i) {
        if (done(value.load(std::memory_order_acquire))) {
            return;
        }
        relax();
    }
    for (T seen = value.load(std::memory_order_acquire); !done(seen);
         seen = value.load(std::memory_order_acquire)) {
        value.wait(seen, std::memory_order_acquire);
    }
}

} // namespace

Clock::Clock(Tick window) : window_{window} {
    assert(window > 0);
}

Clock::~Clock() {
    stopping_ = true;
    round_.fetch_add(1, std::memory_order_release);
    round_.notify_all();
    for (std::thread& thread : threads_) {
        thread.join();
    }
}

void Clock::add_domain(Scheduler& scheduler) {
    assert(threads_.empty() && "domains must all exist before the clock first runs");
    scheduler.join_clock(*this);
    domains_.push_back(std::make_unique<Domain>(Domain{&scheduler, {}, {}, {}}));
}

Clock::Domain& Clock::domain_of(Scheduler& scheduler) {
    for (const auto& domain : domains_) {
        if (domain->scheduler == &scheduler) {
            return *domain;
        }
    }
    throw std::logic_error{"that scheduler isn't one of this clock's domains"};
}

u32 Clock::add_handler(Handler handler) {
    handlers_.push_back(std::move(handler));
    return static_cast<u32>(handlers_.size() - 1);
}

void Clock::post(Scheduler& from, Scheduler& to, u32 handler, const Arguments& arguments) {
    const auto target = std::ranges::find_if(
        domains_, [&](const auto& domain) { return domain->scheduler == &to; });
    if (target == domains_.end()) {
        throw std::logic_error{"that scheduler isn't one of this clock's domains"};
    }
    domain_of(from).posts.push_back(
        {static_cast<u32>(target - domains_.begin()), handler, arguments});
}

void Clock::serialize(StateArchive& archive) {
    for (const auto& domain : domains_) {
        archive(domain->posts);
    }
}

void Clock::stall_until_boundary(Scheduler& from, std::function<void()> action) {
    if (!from.has_current()) {
        throw std::logic_error{"only a process can wait for another domain"};
    }

    Process& process = from.current();
    domain_of(from).stalls.push_back({&process, std::move(action)});
    process.block("another domain");
}

void Clock::start_threads() {
    for (std::size_t index = 1; index < domains_.size(); ++index) {
        threads_.emplace_back([this, index] { work(index); });
    }
}

void Clock::run_domain(Domain& domain, Tick boundary) {
    const auto started = std::chrono::steady_clock::now();
    try {
        domain.scheduler->run_until(boundary);
    } catch (...) {
        domain.failure = std::current_exception();
    }
    domain.running += std::chrono::steady_clock::now() - started;
}

Clock::HostTime Clock::host_time() const {
    HostTime time{.running = {}, .meeting = meeting_};
    for (const auto& domain : domains_) {
        time.running.push_back(domain->running);
    }
    return time;
}

void Clock::work(std::size_t index) {
    u64 seen = 0;

    for (;;) {
        wait_for(round_, [seen](u64 round) { return round != seen; });
        seen = round_.load(std::memory_order_acquire);
        if (stopping_) {
            return;
        }

        run_domain(*domains_[index], boundary_);

        if (running_.fetch_sub(1, std::memory_order_acq_rel) == 1) {
            running_.notify_one();
        }
    }
}

void Clock::run_until(Tick target) {
    if (domains_.size() > 1 && threads_.empty()) {
        start_threads();
    }

    while (time_ < target) {
        const Tick boundary = std::min(target, (time_ / window_ + 1) * window_);

        boundary_ = boundary;
        running_.store(static_cast<u32>(domains_.size() - 1), std::memory_order_release);
        round_.fetch_add(1, std::memory_order_release);
        round_.notify_all();

        run_domain(*domains_[0], boundary);
        wait_for(running_, [](u32 left) { return left == 0; });

        for (const auto& domain : domains_) {
            if (domain->failure) {
                std::rethrow_exception(std::exchange(domain->failure, nullptr));
            }
        }

        const auto meeting = std::chrono::steady_clock::now();
        meet(boundary);
        meeting_ += std::chrono::steady_clock::now() - meeting;
        time_ = boundary;
    }
}

// Every domain has reached the boundary, so nothing else is running.
void Clock::meet(Tick boundary) {
    for (const auto& domain : domains_) {
        domain->scheduler->reach(boundary);
    }

    for (const auto& transfer : transfers_) {
        transfer(boundary);
    }

    for (const auto& domain : domains_) {
        // Posting here only reaches the next boundary, which keeps the order fixed.
        std::vector<Post> posts = std::exchange(domain->posts, {});
        for (const Post& post : posts) {
            handlers_.at(post.handler)(post.arguments);
        }
    }

    for (const auto& domain : domains_) {
        for (Stall& stall : domain->stalls) {
            stall.action();
            stall.process->wake(boundary);
        }
        domain->stalls.clear();
    }

    // A boundary changes domains outside their events, so idle processes look again.
    for (const auto& domain : domains_) {
        domain->scheduler->note_happening();
    }
    finish_boundary();
}

void Clock::finish_boundary() {
    for (const auto& ending : endings_) {
        ending();
    }
}
