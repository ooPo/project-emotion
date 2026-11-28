#include "iop/dvd_timing.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

// The times a console's drive took, in docs/hardware/iop-hardware.md, reading a single-layer DVD at
// its maximum speed. The model's are within these bounds.

namespace {

constexpr double ms = DvdTiming::cycles_per_millisecond;

// Reads one after another, each asked for as the last ends, returning the last one's time.
struct Reader {
    DvdTiming drive;
    u64 now = 0;
    double read(u32 start, u32 count) {
        const u64 done = drive.read(now, start, count, 0);
        const double took = static_cast<double>(done - now) / ms;
        now = done;
        return took;
    }
    void pause(double milliseconds) { now += static_cast<u64>(milliseconds * ms); }
};

} // namespace

TEST_CASE("DVD timing: a seek takes longer the farther it goes") {
    Reader r;
    r.read(100'000, 1);
    const double near = r.read(104'096, 1);
    r.read(100'000, 1);
    const double far = r.read(362'144, 1);
    CHECK(near == Catch::Approx(88.0).margin(5));
    CHECK(far == Catch::Approx(169.0).margin(5));
}

TEST_CASE("DVD timing: the same sector again takes the command's time") {
    Reader r;
    r.read(300'000, 1);
    CHECK(r.read(300'000, 1) == Catch::Approx(1.1).margin(0.1));
}

TEST_CASE(
    "DVD timing: after a seek, the next three blocks are in the window, and the fourth isn't") {
    Reader r;
    r.read(300'000, 16);
    r.pause(200);
    CHECK(r.read(300'048, 16) < 3);
    Reader s;
    s.read(300'000, 16);
    s.pause(200);
    CHECK(s.read(300'064, 16) > 45);
}

TEST_CASE("DVD timing: reading back into a block already read seeks") {
    Reader r;
    r.read(300'000, 16);
    CHECK(r.read(300'001, 16) > 45);
}

TEST_CASE("DVD timing: the window moves forward once a read reaches its second half") {
    Reader r;
    r.read(300'000, 16);
    r.read(300'032, 16);
    r.pause(50);
    CHECK(r.read(300'064, 1) < 2);
    Reader s;
    s.read(300'000, 16);
    s.read(300'016, 16);
    s.pause(50);
    CHECK(s.read(300'064, 1) > 45);
}

TEST_CASE("DVD timing: streaming in order runs at the disc's rate, faster towards the outside") {
    // 127 reads of 16 sectors after the first: 471 ms near the inside, 299 near the outside.
    const auto stream = [](u32 from) {
        Reader r;
        r.read(from, 16);
        double total = 0;
        for (u32 i = 1; i < 128; ++i) {
            total += r.read(from + 16 * i, 16);
        }
        return total;
    };
    CHECK(stream(20'000) == Catch::Approx(471).epsilon(0.1));
    CHECK(stream(300'000) == Catch::Approx(375).epsilon(0.1));
    CHECK(stream(580'000) == Catch::Approx(299).epsilon(0.1));
}

TEST_CASE("DVD timing: a 64-sector read, as CDVDMAN makes from a long one, fills the window") {
    Reader r;
    r.read(300'000, 64);
    CHECK(r.read(300'064, 64) == Catch::Approx(57).margin(5));
}
