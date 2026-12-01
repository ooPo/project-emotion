#include "machine/overlap.h"
#include "machine/ps2.h"

#include <catch2/catch_test_macros.hpp>
#include <vector>

// The realtime machine's overlap (docs/overlap.md), through a whole machine: lists sent on
// channel 1, each ending with a write of the GS's FINISH, as a game that sends a frame as one
// list does.

namespace {

constexpr u32 d1_chcr = 0x10009000;
constexpr u32 d1_madr = 0x10009010;
constexpr u32 d1_qwc = 0x10009020;
constexpr u32 d_ctrl = 0x1000E000;
constexpr u32 intc_stat = 0x1000F000;
constexpr u32 gs_csr = 0x12001000;
constexpr u32 gs_imr = 0x12001010;
constexpr u32 chcr_start = 1u << 8;
constexpr u32 chcr_from_memory = 1u << 0;
constexpr u32 csr_finish = 1u << 1;
constexpr u32 intc_gs = 1u << 0;
constexpr u32 list = 0x00100000;
constexpr u32 list_quadwords = 30'000;

struct Rig {
    explicit Rig(bool overlap) : ps2{make_realtime({}, settings(overlap))} {
        ps2.machine.set_threads(0);
        ps2.bus.write<u32>(d_ctrl, 1);
        ps2.bus.write<u64>(gs_imr, 0x7D00); // Every interrupt masked but FINISH
        // NOPs, then a DIRECT of one packet that writes FINISH.
        const std::vector<u32> end = {0,   0, 0, 0x50000002, 0x00008001, 0x10000000,
                                      0xE, 0, 0, 0,          0x61,       0};
        for (std::size_t i = 0; i < end.size(); ++i) {
            ps2.bus.write<u32>(list + (list_quadwords - 3) * 16 + static_cast<u32>(i * 4), end[i]);
        }
    }

    static RealtimeSettings settings(bool overlap) {
        RealtimeSettings settings;
        settings.licences.overlap = overlap;
        return settings;
    }

    void run(u64 cycles) {
        now += cycles * ticks_per_ee_cycle;
        ps2.machine.run_until(now);
    }
    void start(u32 skipped = 0) {
        ps2.bus.write<u32>(d1_madr, list + skipped * 16);
        ps2.bus.write<u32>(d1_qwc, list_quadwords - skipped);
        ps2.bus.write<u32>(d1_chcr, chcr_start | chcr_from_memory);
    }
    bool busy() { return (ps2.bus.read<u32>(d1_chcr) & chcr_start) != 0; }
    bool interrupted() { return (ps2.bus.read<u32>(intc_stat) & intc_gs) != 0; }
    bool finish_flag() { return (ps2.bus.read<u32>(gs_csr) & csr_finish) != 0; }
    void acknowledge() {
        ps2.bus.write<u32>(intc_stat, intc_gs);
        ps2.bus.write<u64>(gs_csr, csr_finish);
    }

    // Sends a list and runs a frame of 400,000 cycles in steps, noting how long after the
    // list's start its end and FINISH were seen, then acknowledges FINISH.
    struct Seen {
        u64 ended = 0;
        u64 finished = 0;
    };
    Seen frame(u32 skipped = 0) {
        Seen seen;
        start(skipped);
        constexpr u64 step = 500;
        for (u64 at = step; at <= 400'000; at += step) {
            run(step);
            if (seen.ended == 0 && !busy()) {
                seen.ended = at;
            }
            if (seen.finished == 0 && interrupted()) {
                seen.finished = at;
                CHECK(finish_flag());
                acknowledge();
                CHECK_FALSE(finish_flag());
                CHECK_FALSE(interrupted());
            }
        }
        return seen;
    }

    Ps2 ps2;
    Tick now = 0;
};

} // namespace

TEST_CASE("overlap: a steady list flies, its end and FINISH told when the last list's came") {
    Rig plain{false};
    Rig flying{true};
    std::vector<Rig::Seen> without;
    std::vector<Rig::Seen> with;
    for (int lists = 0; lists < 7; ++lists) {
        without.push_back(plain.frame());
        with.push_back(flying.frame());
    }

    // Each list raises FINISH once, with the licence or without, and none is left over.
    for (const auto& seen : without) {
        CHECK(seen.ended != 0);
        CHECK(seen.finished != 0);
    }
    for (const auto& seen : with) {
        CHECK(seen.ended != 0);
        CHECK(seen.finished != 0);
    }
    CHECK_FALSE(plain.interrupted());
    CHECK_FALSE(flying.interrupted());

    // The first lists are watched, until two have been as long as each other, and the rest
    // fly, with nothing sent late or left untold.
    REQUIRE(flying.ps2.overlap != nullptr);
    const Overlap::Counts counts = flying.ps2.overlap->counts();
    CHECK(counts.lists == 7);
    CHECK(counts.flown >= 4);
    CHECK(counts.landed_early == 0);
    CHECK(counts.finishes_told == counts.flown);
    CHECK(counts.finishes_untold == 0);
    CHECK(counts.late == 0);
    CHECK(plain.ps2.overlap->counts().flown == 0);

    // Before any flies the two machines are the same machine.
    CHECK(with[0].ended == without[0].ended);
    CHECK(with[0].finished == without[0].finished);
    CHECK(with[1].ended == without[1].ended);
    CHECK(with[1].finished == without[1].finished);
    // A flying list's FINISH comes when the last list's did. That's up to a lookahead sooner
    // than without the licence, as VIF1 has the whole list at once and never waits for word of
    // what it took to cross back; and from one flight to the next it's the same. Its end is
    // told when VIF1 ran dry, not when the DMAC had sent it all.
    for (std::size_t i = with.size() - 3; i < with.size(); ++i) {
        INFO("list " << i);
        CHECK(with[i].finished <= without[i].finished);
        CHECK(with[i].finished + 20'000 >= without[i].finished);
        CHECK(with[i].finished == with[i - 1].finished);
        CHECK(with[i].ended >= without[i].ended);
        CHECK(with[i].ended <= with[i].finished + 1'000);
    }
}

TEST_CASE("overlap: lists of uneven lengths don't fly") {
    Rig rig{true};
    for (int lists = 0; lists < 8; ++lists) {
        // A whole list, then one a quarter shorter, and so on.
        const Rig::Seen seen = rig.frame(lists % 2 == 0 ? 0 : list_quadwords / 4);
        CHECK(seen.ended != 0);
        CHECK(seen.finished != 0);
    }
    CHECK(rig.ps2.overlap->counts().lists == 8);
    CHECK(rig.ps2.overlap->counts().flown == 0);
}

TEST_CASE("overlap: a write the EE's side can't answer for lands the flight") {
    Rig rig{true};
    for (int lists = 0; lists < 5; ++lists) {
        rig.frame();
    }
    const u64 flown = rig.ps2.overlap->counts().flown;
    REQUIRE(flown >= 2);
    REQUIRE(rig.ps2.overlap->counts().landed_early == 0);

    // Mid-flight, SIGNAL is unmasked as well: the GS must be asked, so the flight ends there,
    // and the list still ends and still raises its FINISH, once, from the GS itself.
    rig.start();
    rig.run(10'000);
    REQUIRE(rig.ps2.overlap->flying());
    rig.ps2.bus.write<u64>(gs_imr, 0x7C00);
    CHECK_FALSE(rig.ps2.overlap->flying());
    CHECK(rig.ps2.overlap->counts().landed_early == 1);
    u32 finishes = 0;
    for (int steps = 0; steps < 800; ++steps) {
        rig.run(500);
        if (rig.interrupted()) {
            ++finishes;
            CHECK(rig.finish_flag());
            rig.acknowledge();
        }
    }
    CHECK_FALSE(rig.busy());
    CHECK(finishes == 1);
    // With SIGNAL unmasked the rule can't tell all the GS may send, so nothing flies.
    rig.frame();
    rig.frame();
    CHECK(rig.ps2.overlap->counts().flown == flown + 1);
}
