#pragma once

// The host's float rounding and denormal handling, which some host float code depends on. Each
// is a guard that sets the mode for a scope and puts back what was there.
//
// Fast VU arithmetic rounds toward zero and treats denormals as zero, as the PS2 does, by setting
// the host's mode for a whole run rather than each instruction, which would double its cost. So
// that host float code elsewhere always sees the same mode whichever thread runs it, each step of
// a domain runs with the standard mode, and only the runs that do fast VU arithmetic change it.

#if defined(__x86_64__) || defined(__i386__)
#include <xmmintrin.h>
#endif

namespace host_float {

#if defined(__x86_64__) || defined(__i386__)

class Mode {
public:
    explicit Mode(unsigned mode) : saved_{_mm_getcsr()} {
        if (saved_ != mode) {
            _mm_setcsr(mode);
        }
    }
    ~Mode() {
        if (_mm_getcsr() != saved_) {
            _mm_setcsr(saved_);
        }
    }

    Mode(const Mode&) = delete;
    Mode& operator=(const Mode&) = delete;

private:
    unsigned saved_;
};

// Every exception masked, rounding to nearest, denormals kept: the state a program starts in.
inline constexpr unsigned standard_mode = 0x1F80;

// Rounding toward zero (bits 13 and 14), with denormal results flushed to zero (bit 15) and
// denormal inputs read as zero (bit 6).
inline constexpr unsigned ps2_mode = standard_mode | 0x6000 | 0x8000 | 0x0040;

#else

class Mode {
public:
    explicit Mode(unsigned) {}
};

inline constexpr unsigned standard_mode = 0;
inline constexpr unsigned ps2_mode = 0;

#endif

inline unsigned current() {
#if defined(__x86_64__) || defined(__i386__)
    return _mm_getcsr();
#else
    return 0;
#endif
}

inline void set(unsigned mode) {
#if defined(__x86_64__) || defined(__i386__)
    if (_mm_getcsr() != mode) {
        _mm_setcsr(mode);
    }
#else
    (void)mode;
#endif
}

// Host float code that isn't the PS2's runs like this.
class StandardRounding : public Mode {
public:
    StandardRounding() : Mode{standard_mode} {}
};

// Fast VU arithmetic runs like this.
class Ps2Rounding : public Mode {
public:
    Ps2Rounding() : Mode{ps2_mode} {}
};

} // namespace host_float
