#pragma once

#include "common/types.h"

#include <chrono>

#if defined(__x86_64__)
#include <x86intrin.h>
#endif

// The host's time for timing the emulator's own work, read cheaply: std::chrono::steady_clock
// costs a call into the kernel's page each time, which was 6% of the reference's thread when
// the clock read it at every step. On x86-64 this reads the processor's cycle counter, which
// counts at a steady rate on every core of a host this is built for, and turns it into
// steady_clock's time by a rate measured once, over a millisecond, when first asked. Elsewhere
// it's steady_clock itself. Within a part in a thousand of steady_clock, which is as good as the
// times it's summed into need.
class HostTime {
public:
    static std::chrono::steady_clock::time_point now() {
#if defined(__x86_64__)
        static const Rate rate = measure();
        const auto ticks = static_cast<double>(__rdtsc() - rate.first_ticks);
        return rate.first_time +
               std::chrono::nanoseconds{static_cast<s64>(ticks * rate.nanoseconds_a_tick)};
#else
        return std::chrono::steady_clock::now();
#endif
    }

private:
#if defined(__x86_64__)
    struct Rate {
        u64 first_ticks;
        std::chrono::steady_clock::time_point first_time;
        double nanoseconds_a_tick;
    };

    static Rate measure() {
        const auto first_time = std::chrono::steady_clock::now();
        const u64 first_ticks = __rdtsc();
        auto time = first_time;
        while (time - first_time < std::chrono::milliseconds{1}) {
            time = std::chrono::steady_clock::now();
        }
        const u64 ticks = __rdtsc() - first_ticks;
        const auto passed =
            static_cast<double>(std::chrono::nanoseconds{time - first_time}.count());
        return {first_ticks, first_time, passed / static_cast<double>(ticks)};
    }
#endif
};

// A moment's pause for a thread that's looking again for something another is about to give
// it, which is cheaper for both than sleeping and being woken.
inline void relax_cpu() {
#if defined(__x86_64__) || defined(__i386__)
    __builtin_ia32_pause();
#elif defined(__aarch64__)
    asm volatile("yield");
#endif
}
