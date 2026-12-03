#include "gif/gif.h"
#include "machine/machine.h"

#include <array>
#include <catch2/catch_test_macros.hpp>
#include <memory>
#include <utility>
#include <vector>

namespace {

constexpr u32 gif_ctrl = 0x10003000;
constexpr u32 gif_mode = 0x10003010;
constexpr u32 gif_stat = 0x10003020;

using Write = std::pair<u8, u64>;
using Writes = std::vector<Write>;

constexpr u64 tag(u32 nloop, bool eop, u32 format, u32 nreg, bool pre = false, u32 prim = 0) {
    return u64{nloop} | (u64{eop} << 15) | (u64{pre} << 46) | (u64{prim} << 47) |
           (u64{format} << 58) | (u64{nreg} << 60);
}

u128 q(u64 high, u64 low) {
    u128 value{};
    value.dwords = {low, high};
    return value;
}

// Stands in for whatever feeds a path.
class Source {
public:
    explicit Source(Scheduler&) {}

    Output<u128> path;
};

// Owns a machine with a GIF and a test-owned producer on each path.
class Rig {
public:
    Rig() { rig_machine_ = std::make_unique<Machine>(make()); }

    void send(u32 path, const u128& value) { sources_[path]->path.try_push(value); }

    void run(Tick cycles = 1000) {
        now_ += cycles * ticks_per_bus_cycle;
        rig_machine_->run_until(now_);
    }

    Gif* gif = nullptr;
    Writes writes;

private:
    Machine make() {
        MachineBuilder m;
        auto& built = m.add<Gif>();

        for (u32 path = 0; path < Gif::path_count; ++path) {
            sources_[path] = &m.add<Source>();
            m.connect(sources_[path]->path, built.paths[path], "path", Gif::fifo_capacity);
        }
        built.attach();

        built.on_gs_write = [this](u8 address, u64 value) { writes.emplace_back(address, value); };
        gif = &built;
        return m.build();
    }

    std::unique_ptr<Machine> rig_machine_;
    std::array<Source*, Gif::path_count> sources_{};
    Tick now_ = 0;
};

u128 word(u32 value) {
    u128 result{};
    result.words[0] = value;
    return result;
}

} // namespace

TEST_CASE("PACKED A+D writes any register") {
    Rig rig;

    rig.send(2, q(0xE, tag(1, true, 0, 1)));
    rig.send(2, q(0x61, 0x1234));
    rig.run();

    CHECK(rig.writes == Writes{{0x61, 0x1234}});
}

TEST_CASE("PRE sends the tag's PRIM") {
    Rig rig;

    rig.send(2, q(0xF, tag(1, true, 0, 1, true, 6)));
    rig.send(2, q(0, 0));
    rig.run();

    CHECK(rig.writes == Writes{{0x00, 6}});
}

TEST_CASE("descriptors repeat for each loop, lowest first") {
    Rig rig;

    rig.send(2, q(0xEE, tag(2, true, 0, 2)));
    for (u64 i = 0; i < 4; ++i) {
        rig.send(2, q(0x40 + i, i));
    }
    rig.run();

    CHECK(rig.writes == Writes{{0x40, 0}, {0x41, 1}, {0x42, 2}, {0x43, 3}});
}

TEST_CASE("sixteen registers are encoded as zero") {
    Rig rig;

    rig.send(2, q(0xEEEEEEEEEEEEEEEE, tag(1, true, 0, 0)));
    for (u64 i = 0; i < 16; ++i) {
        rig.send(2, q(0x40, i));
        rig.run();
    }

    CHECK(rig.writes.size() == 16);
}

TEST_CASE("PACKED RGBA gathers its channels and uses Q from the last STQ") {
    Rig rig;

    rig.send(2, q(0x12, tag(1, true, 0, 2)));
    rig.send(2, q(0x30000000, 0x2000000010000000)); // STQ
    rig.send(2, q(0x000000DD000000CC, 0x000000BB000000AA));
    rig.run();

    REQUIRE(rig.writes.size() == 2);
    CHECK(rig.writes[0] == Write{0x02, 0x2000000010000000});
    CHECK(rig.writes[1] == Write{0x01, 0x30000000'DDCCBBAA});
}

TEST_CASE("a new tag resets Q to one") {
    Rig rig;

    rig.send(2, q(0x1, tag(1, true, 0, 1)));
    rig.send(2, q(0, 0));
    rig.run();

    CHECK(rig.writes[0].second >> 32 == 0x3F800000);
}

TEST_CASE("PACKED UV keeps fourteen bits of each") {
    Rig rig;

    rig.send(2, q(0x3, tag(1, true, 0, 1)));
    rig.send(2, q(0, 0x0000FFFF0000FFFF));
    rig.run();

    CHECK(rig.writes[0] == Write{0x03, 0x3FFF3FFF});
}

TEST_CASE("PACKED XYZF2 unpacks its fields") {
    Rig rig;

    rig.send(2, q(0x4, tag(1, true, 0, 1)));
    rig.send(2, q((u64{0xAB} << 36) | 0x0123450, 0x0000222200001111));
    rig.run();

    CHECK(rig.writes[0] == Write{0x04, 0xAB012345'22221111});
}

TEST_CASE("the ADC bit turns a vertex into its no-draw form") {
    Rig rig;

    rig.send(2, q(0x54, tag(1, true, 0, 2)));
    rig.send(2, q(u64{1} << 47, 0));
    rig.send(2, q((u64{1} << 47) | 0x77, 0));
    rig.run();

    CHECK(rig.writes[0].first == 0x0C);
    CHECK(rig.writes[1].first == 0x0D);
    CHECK(rig.writes[1].second >> 32 == 0x77);
}

TEST_CASE("PACKED XYZ2 keeps a 32-bit Z") {
    Rig rig;

    rig.send(2, q(0x5, tag(1, true, 0, 1)));
    rig.send(2, q(0xDEADBEEF, 0x0000222200001111));
    rig.run();

    CHECK(rig.writes[0] == Write{0x05, 0xDEADBEEF'22221111});
}

TEST_CASE("PACKED FOG moves into the top byte") {
    Rig rig;

    rig.send(2, q(0xA, tag(1, true, 0, 1)));
    rig.send(2, q(u64{0xAB} << 36, 0));
    rig.run();

    CHECK(rig.writes[0] == Write{0x0A, u64{0xAB} << 56});
}

TEST_CASE("NOP writes nothing") {
    Rig rig;

    rig.send(2, q(0xF, tag(1, true, 0, 1)));
    rig.send(2, q(1, 1));
    rig.run();

    CHECK(rig.writes.empty());
}

TEST_CASE("other descriptors pass their low doubleword through") {
    Rig rig;

    rig.send(2, q(0x6, tag(1, true, 0, 1)));
    rig.send(2, q(0xFFFF, 0x1234));
    rig.run();

    CHECK(rig.writes[0] == Write{0x06, 0x1234});
}

TEST_CASE("REGLIST sends a register per doubleword") {
    Rig rig;

    rig.send(2, q(0x54, tag(1, true, 1, 2)));
    rig.send(2, q(0xBBBB, 0xAAAA));
    rig.run();

    CHECK(rig.writes == Writes{{0x04, 0xAAAA}, {0x05, 0xBBBB}});
}

TEST_CASE("PRE is ignored in REGLIST, as measured") {
    Rig rig;

    rig.send(2, q(0x4, tag(1, true, 1, 1, true, 3)));
    rig.send(2, q(0xBBBB, 0xAAAA));
    rig.run();

    CHECK(rig.writes == Writes{{0x04, 0xAAAA}});
}

TEST_CASE("REGLIST discards the unused half of an odd count") {
    Rig rig;

    rig.send(2, q(0x4, tag(1, true, 1, 1)));
    rig.send(2, q(0xBBBB, 0xAAAA));
    rig.run();

    CHECK(rig.writes == Writes{{0x04, 0xAAAA}});
}

TEST_CASE("IMAGE sends both doublewords to HWREG") {
    Rig rig;

    rig.send(2, q(0, tag(1, true, 2, 0)));
    rig.send(2, q(0xBBBB, 0xAAAA));
    rig.run();

    CHECK(rig.writes == Writes{{0x54, 0xAAAA}, {0x54, 0xBBBB}});
}

TEST_CASE("a path keeps the GIF until end of packet") {
    Rig rig;

    rig.send(2, q(0xE, tag(1, false, 0, 1)));
    rig.send(2, q(0x40, 3));
    rig.run();
    rig.send(0, q(0xE, tag(1, true, 0, 1)));
    rig.send(0, q(0x40, 1));
    rig.send(2, q(0xE, tag(1, true, 0, 1)));
    rig.send(2, q(0x40, 3));
    rig.run();

    CHECK(rig.writes == Writes{{0x40, 3}, {0x40, 3}, {0x40, 1}});
}

TEST_CASE("the highest priority path goes first") {
    Rig rig;

    for (const u32 path : {2u, 1u, 0u}) {
        rig.send(path, q(0xE, tag(1, true, 0, 1)));
        rig.send(path, q(0x40, path));
    }
    rig.run();

    CHECK(rig.writes == Writes{{0x40, 0}, {0x40, 1}, {0x40, 2}});
}

TEST_CASE("the mask holds PATH3 in its FIFO") {
    Rig rig;

    rig.gif->write(gif_mode, 4, word(1));
    rig.send(2, q(0xE, tag(1, true, 0, 1)));
    rig.send(2, q(0x40, 3));
    rig.run();

    CHECK(rig.writes.empty());
    CHECK(rig.gif->read(gif_stat, 4).words[0] >> 24 == 2);
    CHECK((rig.gif->read(gif_stat, 4).words[0] & 1) != 0);

    rig.gif->write(gif_mode, 4, word(0));
    rig.run();

    CHECK(rig.writes.size() == 1);
}

TEST_CASE("the mask waits for the current packet") {
    Rig rig;

    rig.send(2, q(0xE, tag(1, false, 0, 1)));
    rig.send(2, q(0x40, 1));
    rig.run();
    rig.gif->write(gif_mode, 4, word(1));
    rig.send(2, q(0xE, tag(1, true, 0, 1)));
    rig.send(2, q(0x40, 2));
    rig.run();

    CHECK(rig.writes.size() == 2);
}

TEST_CASE("pausing stops transfers") {
    Rig rig;

    rig.gif->write(gif_ctrl, 4, word(8));
    rig.send(2, q(0xE, tag(1, true, 0, 1)));
    rig.send(2, q(0x40, 1));
    rig.run();
    CHECK(rig.writes.empty());

    rig.gif->write(gif_ctrl, 4, word(0));
    rig.run();
    CHECK(rig.writes.size() == 1);
}

TEST_CASE("reset clears a stuck packet and the FIFO") {
    Rig rig;

    rig.gif->write(gif_mode, 4, word(1));
    rig.send(2, q(0, 0));
    rig.gif->write(gif_ctrl, 4, word(1));

    CHECK(rig.gif->read(gif_stat, 4).words[0] == 0);
}

TEST_CASE("an empty tag can end a packet") {
    Rig rig;

    rig.send(2, q(0, tag(0, false, 0, 1)));
    rig.send(2, q(0, tag(0, true, 0, 1)));
    rig.run();
    rig.send(0, q(0xE, tag(1, true, 0, 1)));
    rig.send(0, q(0x40, 1));
    rig.run();

    CHECK(rig.writes.size() == 1);
}

TEST_CASE("GIF_CNT counts PATH3's quadwords, a step ahead inside a packet, as a PS2 does") {
    // experiments/2026-12-02/gif-cnt on a console: bits 20 to 29 go up by one for each
    // quadword taken from PATH3, and by one more while a packet waits for its next tag,
    // which that tag then doesn't add; a reset clears neither.
    constexpr u32 gif_cnt = 0x10003080;
    Rig rig;
    const auto count = [&] { return (rig.gif->read(gif_cnt, 4).words[0] >> 20) & 0x3FF; };
    const auto low = [&] { return rig.gif->read(gif_cnt, 4).words[0] & 0xFFFFF; };
    const auto packet = [&](u32 loops, bool eop) {
        rig.send(Gif::path3, q(0xF, tag(loops, eop, 0, 1)));
        for (u32 i = 0; i < loops; ++i) {
            rig.send(Gif::path3, q(0, 0));
        }
        rig.run();
    };
    CHECK(count() == 0);
    packet(1, true);
    CHECK(count() == 2);
    CHECK(low() == 0x10000); // No loops left, one register
    packet(4, true);
    CHECK(count() == 7);
    rig.gif->write(gif_ctrl, 4, u128{.words = {1, 0, 0, 0}});
    CHECK(count() == 7);
    packet(1, false); // Left open: one further on
    CHECK(count() == 10);
    packet(1, false); // The tag it waited for adds nothing
    CHECK(count() == 12);
    packet(1, true);
    CHECK(count() == 13);
    packet(1, false);
    rig.gif->write(gif_ctrl, 4, u128{.words = {1, 0, 0, 0}}); // A reset keeps the one
    packet(1, true);
    CHECK(count() == 18);
}
