#include "machine/ps2.h"

#include <algorithm>
#include <array>
#include <catch2/catch_test_macros.hpp>
#include <cstring>

// These run through a whole machine, so that DMA really reaches the GS.

namespace {

constexpr u32 d2_chcr = 0x1000A000;
constexpr u32 d2_madr = 0x1000A010;
constexpr u32 d2_qwc = 0x1000A020;
constexpr u32 d2_tadr = 0x1000A030;
constexpr u32 d_ctrl = 0x1000E000;
constexpr u32 d_stat = 0x1000E010;
constexpr u32 d_pcr = 0x1000E020;

constexpr u32 chcr_chain = 1u << 2;
constexpr u32 chcr_tie = 1u << 7;
constexpr u32 chcr_start = 1u << 8;

constexpr u32 data = 0x00100000;
constexpr u64 gs_register_test = 0x40; // SCISSOR_1, which only stores what's written

constexpr u32 tag_refe = 0;
constexpr u32 tag_cnt = 1;
constexpr u32 tag_next = 2;
constexpr u32 tag_ref = 3;
constexpr u32 tag_call = 5;
constexpr u32 tag_ret = 6;
constexpr u32 tag_end = 7;

u128 q(u64 high, u64 low) {
    u128 value{};
    value.dwords = {low, high};
    return value;
}

constexpr u64 dma_tag(u32 qwc, u32 id, u32 address = 0, bool irq = false) {
    return u64{qwc} | (u64{id} << 28) | (u64{irq} << 31) | (u64{address} << 32);
}

class Rig {
public:
    Rig() { ps2.bus.write<u32>(d_ctrl, 1); }

    void put(u32 address, const u128& value) { ps2.bus.write<u128>(address, value); }

    void put_packet(u32 address, u64 value) {
        // A GIF packet of one A+D write.
        put(address, q(0xE, 1 | (u64{1} << 15) | (u64{1} << 60)));
        put(address + 16, q(gs_register_test, value));
    }

    void run(u64 cycles = 10'000) {
        now += cycles * ticks_per_ee_cycle;
        ps2.machine.run_until(now);
    }

    void start_normal(u32 address, u32 quadwords) {
        ps2.bus.write<u32>(d2_madr, address);
        ps2.bus.write<u32>(d2_qwc, quadwords);
        ps2.bus.write<u32>(d2_chcr, chcr_start);
    }

    void start_chain(u32 address, u32 flags = 0) {
        ps2.bus.write<u32>(d2_tadr, address);
        ps2.bus.write<u32>(d2_qwc, 0);
        ps2.bus.write<u32>(d2_chcr, chcr_start | chcr_chain | flags);
    }

    u64 gs_value() const { return ps2.gs.general_register(gs_register_test); }
    u32 chcr() { return ps2.bus.read<u32>(d2_chcr); }
    u32 stat() { return ps2.bus.read<u32>(d_stat); }

    Ps2 ps2 = make_ps2();
    Tick now = 0;
};

} // namespace

TEST_CASE("normal mode transfers QWC quadwords") {
    Rig rig;
    rig.put_packet(data, 0xABCD);

    rig.start_normal(data, 2);
    rig.run();

    CHECK(rig.gs_value() == 0xABCD);
    CHECK((rig.chcr() & chcr_start) == 0);
    CHECK(rig.ps2.bus.read<u32>(d2_qwc) == 0);
    CHECK(rig.ps2.bus.read<u32>(d2_madr) == data + 32);
}

TEST_CASE("finishing sets the channel's status bit") {
    Rig rig;
    rig.put_packet(data, 1);

    rig.start_normal(data, 2);
    rig.run();

    CHECK((rig.stat() & (1u << 2)) != 0);
}

TEST_CASE("writing D_STAT clears status and toggles masks") {
    Rig rig;
    rig.put_packet(data, 1);
    rig.start_normal(data, 2);
    rig.run();

    rig.ps2.bus.write<u32>(d_stat, 1u << 2);
    CHECK((rig.stat() & (1u << 2)) == 0);

    rig.ps2.bus.write<u32>(d_stat, 1u << 18);
    CHECK((rig.stat() & (1u << 18)) != 0);
    rig.ps2.bus.write<u32>(d_stat, 1u << 18);
    CHECK((rig.stat() & (1u << 18)) == 0);
}

TEST_CASE("an unmasked channel raises INT1") {
    Rig rig;
    rig.ps2.bus.write<u32>(d_stat, 1u << 18);
    rig.put_packet(data, 1);

    rig.start_normal(data, 2);
    rig.run();
    CHECK((rig.ps2.ee.state().cop0[cop0::cause] & cop0::cause_ip3) != 0);

    rig.ps2.bus.write<u32>(d_stat, 1u << 2);
    CHECK((rig.ps2.ee.state().cop0[cop0::cause] & cop0::cause_ip3) == 0);
}

TEST_CASE("a transfer takes time, at one quadword per bus cycle") {
    Rig rig;
    rig.put_packet(data, 1);

    rig.start_normal(data, 2);
    CHECK((rig.chcr() & chcr_start) != 0);
}

TEST_CASE("nothing moves until D_CTRL enables the DMAC") {
    Rig rig;
    rig.ps2.bus.write<u32>(d_ctrl, 0);
    rig.put_packet(data, 0x77);

    rig.start_normal(data, 2);
    rig.run();
    CHECK(rig.gs_value() == 0);
    CHECK((rig.chcr() & chcr_start) != 0);

    rig.ps2.bus.write<u32>(d_ctrl, 1);
    rig.run();
    CHECK(rig.gs_value() == 0x77);
}

TEST_CASE("a transfer longer than the FIFO completes through backpressure") {
    Rig rig;

    for (u32 i = 0; i < 40; ++i) {
        rig.put_packet(data + i * 32, 1000 + i);
    }

    rig.start_normal(data, 80);
    rig.run(100'000);

    CHECK(rig.gs_value() == 1039);
    CHECK((rig.chcr() & chcr_start) == 0);
}

// On hardware the channel also stalls once the GIF's FIFO is full. The GIF is in another
// domain, and the channel hands each quadword to the clock as it goes, so it can't tell; see
// docs/discoveries.md.
TEST_CASE("a masked PATH3 holds its data back from the GS until unmasked") {
    Rig rig;
    rig.ps2.bus.write<u32>(0x10003010, 1);

    for (u32 i = 0; i < 40; ++i) {
        rig.put_packet(data + i * 32, 1000 + i);
    }

    rig.start_normal(data, 80);
    rig.run(100'000);

    CHECK(rig.gs_value() == 0);

    rig.ps2.bus.write<u32>(0x10003010, 0);
    rig.run(100'000);

    CHECK((rig.chcr() & chcr_start) == 0);
    CHECK(rig.gs_value() == 1039);
}

TEST_CASE("chain cnt runs on through consecutive tags") {
    Rig rig;

    rig.put(data, q(0, dma_tag(2, tag_cnt)));
    rig.put_packet(data + 16, 1);
    rig.put(data + 48, q(0, dma_tag(2, tag_end)));
    rig.put_packet(data + 64, 2);

    rig.start_chain(data);
    rig.run();

    CHECK(rig.gs_value() == 2);
    CHECK((rig.chcr() & chcr_start) == 0);
}

TEST_CASE("with TTE, the GIF's channel sends no tag, as on a PS2") {
    // A tag's upper half sent on would read as a GIFtag that leaves PATH3 in its packet
    // (scripts/gif-dma-probe's chain-tte-zero).
    Rig rig;

    rig.put(data, q(0, dma_tag(2, tag_cnt)));
    rig.put_packet(data + 16, 1);
    rig.put(data + 48, q(0, dma_tag(0, tag_end)));

    rig.start_chain(data, 1u << 6);
    rig.run();

    CHECK(rig.gs_value() == 1);
    CHECK((rig.chcr() & chcr_start) == 0);
    CHECK(rig.ps2.bus.read<u32>(0x10003020) == 0); // GIF_STAT: no path active
}

TEST_CASE("chain next jumps to the tag's address") {
    Rig rig;

    rig.put(data, q(0, dma_tag(2, tag_next, data + 0x100)));
    rig.put_packet(data + 16, 1);
    rig.put(data + 0x100, q(0, dma_tag(2, tag_end)));
    rig.put_packet(data + 0x110, 2);

    rig.start_chain(data);
    rig.run();

    CHECK(rig.gs_value() == 2);
}

TEST_CASE("chain ref and refe read data from elsewhere") {
    Rig rig;

    rig.put_packet(data + 0x200, 1);
    rig.put_packet(data + 0x300, 2);
    rig.put(data, q(0, dma_tag(2, tag_ref, data + 0x200)));
    rig.put(data + 16, q(0, dma_tag(2, tag_refe, data + 0x300)));

    rig.start_chain(data);
    rig.run();

    CHECK(rig.gs_value() == 2);
    CHECK((rig.chcr() & chcr_start) == 0);
}

TEST_CASE("chain call and ret nest through the address stack") {
    Rig rig;

    rig.put(data, q(0, dma_tag(0, tag_call, data + 0x100)));
    rig.put(data + 16, q(0, dma_tag(2, tag_end)));
    rig.put_packet(data + 32, 3);

    rig.put(data + 0x100, q(0, dma_tag(0, tag_call, data + 0x200)));
    rig.put(data + 0x110, q(0, dma_tag(0, tag_ret)));

    rig.put(data + 0x200, q(0, dma_tag(2, tag_ret)));
    rig.put_packet(data + 0x210, 2);

    rig.start_chain(data);
    rig.run();

    CHECK(rig.gs_value() == 3);
    CHECK((rig.chcr() & chcr_start) == 0);
}

TEST_CASE("a third nested call stops the chain at its tag, as a PS2 does") {
    Rig rig;

    rig.put(data, q(0, dma_tag(0, tag_call, data + 0x100)));
    rig.put(data + 0x100, q(0, dma_tag(0, tag_call, data + 0x200)));
    rig.put(data + 0x200, q(0, dma_tag(2, tag_call, data + 0x300)));
    rig.put_packet(data + 0x210, 7);
    rig.put(data + 0x300, q(0, dma_tag(2, tag_ret)));
    rig.put_packet(data + 0x310, 8);

    rig.start_chain(data);
    rig.run();

    CHECK((rig.chcr() & chcr_start) == 0);
    CHECK(rig.gs_value() != 7); // Its data never went
    CHECK(rig.gs_value() != 8);
    CHECK(rig.ps2.bus.read<u32>(d2_tadr) == data + 0x200); // At the tag
    CHECK(rig.ps2.bus.read<u32>(d2_madr) == data + 0x210); // At its data
}

TEST_CASE("a final ret ends the chain") {
    Rig rig;

    rig.put(data, q(0, dma_tag(2, tag_ret)));
    rig.put_packet(data + 16, 5);

    rig.start_chain(data);
    rig.run();

    CHECK(rig.gs_value() == 5);
    CHECK((rig.chcr() & chcr_start) == 0);
}

TEST_CASE("a tag's IRQ bit ends the chain only with TIE set") {
    Rig rig;

    rig.put(data, q(0, dma_tag(2, tag_cnt, 0, true)));
    rig.put_packet(data + 16, 1);
    rig.put(data + 48, q(0, dma_tag(2, tag_end)));
    rig.put_packet(data + 64, 2);

    SECTION("with TIE") {
        rig.start_chain(data, chcr_tie);
        rig.run();
        CHECK(rig.gs_value() == 1);
    }
    SECTION("without TIE") {
        rig.start_chain(data);
        rig.run();
        CHECK(rig.gs_value() == 2);
    }
    CHECK((rig.chcr() & chcr_start) == 0);
}

TEST_CASE("CHCR records the last tag") {
    Rig rig;

    rig.put(data, q(0, dma_tag(0, tag_end) | (0xAB00u << 0)));

    rig.start_chain(data);
    rig.run();

    CHECK(rig.chcr() >> 28 == tag_end);
}

TEST_CASE("a chain can resume with data left") {
    Rig rig;

    rig.put_packet(data, 9);
    rig.ps2.bus.write<u32>(d2_madr, data);
    rig.ps2.bus.write<u32>(d2_qwc, 2);
    rig.ps2.bus.write<u32>(d2_chcr, chcr_start | chcr_chain | (tag_end << 28));
    rig.run();

    CHECK(rig.gs_value() == 9);
    CHECK((rig.chcr() & chcr_start) == 0);
}

TEST_CASE("the scratchpad can be a source") {
    Rig rig;
    auto& scratchpad = rig.ps2.ee.state().scratchpad;

    const u128 header = q(0xE, 1 | (u64{1} << 15) | (u64{1} << 60));
    const u128 payload = q(gs_register_test, 0x5A5A);
    std::copy_n(reinterpret_cast<const u8*>(&header), 16, scratchpad.begin() + 0x100);
    std::copy_n(reinterpret_cast<const u8*>(&payload), 16, scratchpad.begin() + 0x110);

    rig.start_normal(0x80000100, 2);
    rig.run();

    CHECK(rig.gs_value() == 0x5A5A);
}

TEST_CASE("the BC0 condition follows D_PCR and D_STAT") {
    Rig rig;

    CHECK(rig.ps2.ee.state().cp0_condition);

    rig.ps2.bus.write<u32>(d_pcr, 1u << 2);
    CHECK_FALSE(rig.ps2.ee.state().cp0_condition);

    rig.put_packet(data, 1);
    rig.start_normal(data, 2);
    rig.run();
    CHECK(rig.ps2.ee.state().cp0_condition);
}

TEST_CASE("a channel with no peer stays busy") {
    Rig rig;

    rig.ps2.bus.write<u32>(0x1000C800, chcr_start);
    rig.run();

    CHECK((rig.ps2.bus.read<u32>(0x1000C800) & chcr_start) != 0);
}

// As our console keeps them (scripts/fpu-probe --set scratchpad).
TEST_CASE("the scratchpad's channels keep whole quadwords of SADR, and MADR without its top bit") {
    Ps2 ps2 = make_ps2();
    constexpr u32 to_scratchpad = 0x1000D400;
    constexpr u32 madr = 0x10;
    constexpr u32 sadr = 0x80;

    ps2.bus.write<u32>(to_scratchpad + sadr, 0x81234028);
    CHECK(ps2.bus.read<u32>(to_scratchpad + sadr) == 0x20);
    ps2.bus.write<u32>(to_scratchpad + sadr, 0x3FFF);
    CHECK(ps2.bus.read<u32>(to_scratchpad + sadr) == 0x3FF0);

    // Memory, though the bit means the scratchpad on other channels.
    ps2.bus.write<u32>(0x1000, 0xB0B0B0B0);
    ps2.bus.write<u32>(0x1000E000, 1);
    ps2.bus.write<u32>(to_scratchpad + madr, 0x80001004);
    CHECK(ps2.bus.read<u32>(to_scratchpad + madr) == 0x1000);
    ps2.bus.write<u32>(to_scratchpad + 0x20, 1);
    ps2.bus.write<u32>(to_scratchpad + sadr, 0x100);
    ps2.bus.write<u32>(to_scratchpad, 0x100);
    CHECK(ps2.bus.read<u32>(to_scratchpad + 0x20) == 0);
    CHECK(ps2.ee.state().scratchpad[0x100] == 0xB0);
}

// As our console does it (scripts/fpu-probe --set interleave).
TEST_CASE("in interleave mode a scratchpad channel skips SQWC of memory after each TQWC") {
    Ps2 ps2 = make_ps2();
    constexpr u32 to_scratchpad = 0x1000D400;
    constexpr u32 d_sqwc = 0x1000E030;

    for (u32 i = 0; i < 16; ++i) {
        ps2.bus.write<u32>(0x1000 + i * 16, 0xA0 + i);
    }
    ps2.bus.write<u32>(0x1000E000, 1);
    ps2.bus.write<u32>(d_sqwc, 1 | (2u << 16)); // Runs of 2, then 1 skipped
    ps2.bus.write<u32>(to_scratchpad + 0x10, 0x1000);
    ps2.bus.write<u32>(to_scratchpad + 0x20, 4);
    ps2.bus.write<u32>(to_scratchpad + 0x80, 0);
    ps2.bus.write<u32>(to_scratchpad, 0x108);

    CHECK(ps2.bus.read<u32>(to_scratchpad + 0x20) == 0);
    const auto& scratchpad = ps2.ee.state().scratchpad;
    CHECK(scratchpad[0x00] == 0xA0);
    CHECK(scratchpad[0x10] == 0xA1);
    CHECK(scratchpad[0x20] == 0xA3); // Past the one skipped
    CHECK(scratchpad[0x30] == 0xA4);
    CHECK(ps2.bus.read<u32>(to_scratchpad + 0x80) == 0x40);
    CHECK(ps2.bus.read<u32>(to_scratchpad + 0x10) == 0x1060);   // The last run's skip too
    CHECK((ps2.bus.read<u32>(to_scratchpad) & 0x10F) == 0x009); // And DIR reads 1
}

TEST_CASE("DMA moves data between memory and the scratchpad, through SADR") {
    Ps2 ps2 = make_ps2();
    constexpr u32 d_ctrl = 0x1000E000;
    constexpr u32 from_scratchpad = 0x1000D000;
    constexpr u32 to_scratchpad = 0x1000D400;
    constexpr u32 madr = 0x10;
    constexpr u32 qwc = 0x20;
    constexpr u32 tadr = 0x30;
    constexpr u32 sadr = 0x80;
    constexpr u32 start = 0x100;
    constexpr u32 chain_mode = 1u << 2;
    constexpr u32 tag_refe = 0u << 28;

    ps2.bus.write<u32>(d_ctrl, 1);

    SECTION("a DMAC register access waits for a transfer in to finish, as on a PS2") {
        for (u32 i = 0; i < 96; ++i) {
            ps2.bus.write<u32>(0x1000 + i * 16, 0xA000 + i);
        }
        ps2.bus.write<u32>(to_scratchpad + madr, 0x1000);
        ps2.bus.write<u32>(to_scratchpad + qwc, 96);
        ps2.bus.write<u32>(to_scratchpad + sadr, 0);
        ps2.bus.write<u32>(to_scratchpad, start);

        // No time passes: the read finds the transfer done, so a second one set up next, as
        // Final Fantasy X does, doesn't cut it short.
        CHECK(ps2.bus.read<u32>(to_scratchpad + qwc) == 0);
        CHECK(ps2.ee.state().scratchpad[95 * 16] == 0x5F);
        CHECK(ps2.ee.state().scratchpad[95 * 16 + 1] == 0xA0);
    }

    SECTION("a normal transfer in") {
        ps2.bus.write<u32>(0x1000, 0x11223344);
        ps2.bus.write<u32>(to_scratchpad + madr, 0x1000);
        ps2.bus.write<u32>(to_scratchpad + qwc, 1);
        ps2.bus.write<u32>(to_scratchpad + sadr, 0x40);
        ps2.bus.write<u32>(to_scratchpad, start);
        ps2.machine.run_until(1000 * ticks_per_ee_cycle);

        CHECK(ps2.ee.state().scratchpad[0x40] == 0x44);
        CHECK(ps2.ee.state().scratchpad[0x43] == 0x11);
        CHECK((ps2.bus.read<u32>(to_scratchpad) & start) == 0);
    }

    SECTION("a source chain in, as libmpeg uses") {
        ps2.bus.write<u32>(0x2000, 0x55667788);
        ps2.bus.write<u32>(0x1000, tag_refe | 1);
        ps2.bus.write<u32>(0x1004, 0x2000);
        ps2.bus.write<u32>(to_scratchpad + qwc, 0);
        ps2.bus.write<u32>(to_scratchpad + tadr, 0x1000);
        ps2.bus.write<u32>(to_scratchpad + sadr, 0x80);
        ps2.bus.write<u32>(to_scratchpad, start | chain_mode);
        ps2.machine.run_until(1000 * ticks_per_ee_cycle);

        CHECK(ps2.ee.state().scratchpad[0x80] == 0x88);
        CHECK((ps2.bus.read<u32>(to_scratchpad) & start) == 0);
    }

    SECTION("a chain in with TTE writes each whole tag ahead of its data") {
        ps2.bus.write<u32>(0x2000, 0x55667788);
        ps2.bus.write<u32>(0x1000, tag_refe | 1);
        ps2.bus.write<u32>(0x1004, 0x2000);
        ps2.bus.write<u32>(0x1008, 0xAABBCCDD);
        ps2.bus.write<u32>(to_scratchpad + qwc, 0);
        ps2.bus.write<u32>(to_scratchpad + tadr, 0x1000);
        ps2.bus.write<u32>(to_scratchpad + sadr, 0x80);
        ps2.bus.write<u32>(to_scratchpad, start | chain_mode | 1u << 6);
        ps2.machine.run_until(1000 * ticks_per_ee_cycle);

        CHECK(ps2.ee.state().scratchpad[0x80] == 0x01); // The tag
        CHECK(ps2.ee.state().scratchpad[0x88] == 0xDD); // Its upper half too
        CHECK(ps2.ee.state().scratchpad[0x90] == 0x88); // Then the data
    }

    SECTION("a normal transfer out") {
        ps2.ee.state().scratchpad[0x10] = 0xAB;
        ps2.bus.write<u32>(from_scratchpad + madr, 0x3000);
        ps2.bus.write<u32>(from_scratchpad + qwc, 1);
        ps2.bus.write<u32>(from_scratchpad + sadr, 0x10);
        ps2.bus.write<u32>(from_scratchpad, start);
        ps2.machine.run_until(1000 * ticks_per_ee_cycle);

        CHECK(ps2.bus.read<u8>(0x3000) == 0xAB);
        CHECK((ps2.bus.read<u32>(from_scratchpad) & start) == 0);
    }
}

TEST_CASE("stopping a running chain keeps its tag, so it can restart where it left off") {
    Ps2 ps2 = make_ps2();
    constexpr u32 d_ctrl = 0x1000E000;
    // VIF1's channel, whose data, all 0, VIF1 takes as NOPs. (The scratchpad's channels can't be
    // caught partway: a register access waits for them to finish.)
    constexpr u32 channel = 0x10009000;
    constexpr u32 tadr = 0x30;
    constexpr u32 qwc = 0x20;
    constexpr u32 start = 0x100;
    constexpr u32 from_memory = 1;
    constexpr u32 chain_mode = 1u << 2;
    constexpr u32 tag_ref = 3u << 28;
    constexpr u32 tag_refe = 0u << 28;
    constexpr u32 quadwords = 64;

    ps2.bus.write<u32>(0x1000, tag_ref | quadwords);
    ps2.bus.write<u32>(0x1004, 0x2000);
    ps2.bus.write<u32>(0x1010, tag_refe | 1);
    ps2.bus.write<u32>(0x1014, 0x3000);

    ps2.bus.write<u32>(d_ctrl, 1);
    ps2.bus.write<u32>(channel + qwc, 0);
    ps2.bus.write<u32>(channel + tadr, 0x1000);
    ps2.bus.write<u32>(channel, start | chain_mode | from_memory);

    // Far enough to read the tag and start the data, but not to finish it.
    ps2.machine.run_until(ps2.machine.scheduler().now() + 20 * ticks_per_bus_cycle);
    REQUIRE(ps2.bus.read<u32>(channel + qwc) != 0);

    ps2.bus.write<u32>(channel, 0);

    const u32 stopped = ps2.bus.read<u32>(channel);
    CHECK((stopped & start) == 0);
    CHECK((stopped >> 28) == 3); // The tag survives the stop.

    // Other fields can't change while the channel runs.
    ps2.bus.write<u32>(channel, stopped | start);
    ps2.bus.write<u32>(channel, start | chain_mode);
    CHECK((ps2.bus.read<u32>(channel) >> 28) == 3);

    ps2.machine.run_until(ps2.machine.scheduler().now() + 10000 * ticks_per_ee_cycle);

    // It went on through the REF's data and then the second tag, the REFE, which ends it.
    CHECK((ps2.bus.read<u32>(channel) & start) == 0);
    CHECK((ps2.bus.read<u32>(channel) >> 28) == 0);
    CHECK(ps2.bus.read<u32>(channel + qwc) == 0);
    CHECK(ps2.bus.read<u32>(channel + tadr) == 0x1020);
}

TEST_CASE("a chain started again partway goes by CHCR's TAG as written, as a PS2 does") {
    constexpr u32 d_ctrl = 0x1000E000;
    constexpr u32 channel = 0x10009000; // VIF1's, whose data, all 0, VIF1 takes as NOPs
    constexpr u32 tadr = 0x30;
    constexpr u32 qwc = 0x20;
    constexpr u32 start = 0x100;
    constexpr u32 chain = (1u << 2) | 1;
    constexpr u32 tag_ref = 3u << 28;
    constexpr u32 tag_refe = 0u << 28;

    // A first tag with 64 quadwords, stopped partway and started again with TAG as `written`.
    const auto resumed = [&](u32 first, u32 written) {
        Ps2 ps2 = make_ps2();
        ps2.bus.write<u32>(0x1000, first | 64);
        ps2.bus.write<u32>(0x1004, 0x2000);
        ps2.bus.write<u32>(0x1010, tag_refe | 1);
        ps2.bus.write<u32>(0x1014, 0x3000);
        ps2.bus.write<u32>(d_ctrl, 1);
        ps2.bus.write<u32>(channel + qwc, 0);
        ps2.bus.write<u32>(channel + tadr, 0x1000);
        ps2.bus.write<u32>(channel, start | chain);
        ps2.machine.run_until(ps2.machine.scheduler().now() + 20 * ticks_per_bus_cycle);
        REQUIRE(ps2.bus.read<u32>(channel + qwc) != 0);
        ps2.bus.write<u32>(channel, 0);
        ps2.bus.write<u32>(channel, start | chain | written);
        ps2.machine.run_until(ps2.machine.scheduler().now() + 10000 * ticks_per_ee_cycle);
        CHECK((ps2.bus.read<u32>(channel) & start) == 0);
        CHECK(ps2.bus.read<u32>(channel + qwc) == 0);
        return ps2.bus.read<u32>(channel + tadr);
    };

    // A REF's data ends the chain when TAG is written as a REFE, with the next tag unread; a
    // REFE's goes on to the next tag when TAG is written as a REF.
    CHECK(resumed(tag_ref, tag_refe) == 0x1010);
    CHECK(resumed(tag_ref, tag_ref) == 0x1020);
    CHECK(resumed(tag_refe, tag_refe) == 0x1010);
    CHECK(resumed(tag_refe, tag_ref) == 0x1020);
}

TEST_CASE("TADR stays at a CNT's tag until its data has gone, as a PS2's does") {
    // scripts/ipu-probe's chain-interludes: a CNT in flight started again as a REF reads its
    // next tag where TADR was left, the CNT's own, and sends the CNT's data again; started
    // again as a CNT it goes on to the tag after the data.
    constexpr u32 d_ctrl = 0x1000E000;
    constexpr u32 channel = 0x10009000; // VIF1's, whose data, all 0, VIF1 takes as NOPs
    constexpr u32 tadr = 0x30;
    constexpr u32 qwc = 0x20;
    constexpr u32 start = 0x100;
    constexpr u32 chain = (1u << 2) | 1;
    constexpr u32 tag_cnt = 1u << 28;
    constexpr u32 tag_ref = 3u << 28;
    constexpr u32 tag_end = 7u << 28;

    // A CNT of 64 quadwords at 0x1000, then an END, stopped partway through the CNT's data.
    const auto stopped_partway = [&](Ps2& ps2) {
        ps2.bus.write<u32>(0x1000, tag_cnt | 64);
        ps2.bus.write<u32>(0x1000 + 65 * 16, tag_end);
        ps2.bus.write<u32>(d_ctrl, 1);
        ps2.bus.write<u32>(channel + qwc, 0);
        ps2.bus.write<u32>(channel + tadr, 0x1000);
        ps2.bus.write<u32>(channel, start | chain);
        ps2.machine.run_until(ps2.machine.scheduler().now() + 20 * ticks_per_bus_cycle);
        REQUIRE(ps2.bus.read<u32>(channel + qwc) != 0);
        ps2.bus.write<u32>(channel, 0);
        CHECK(ps2.bus.read<u32>(channel + tadr) == 0x1000);
    };
    {
        Ps2 ps2 = make_ps2();
        stopped_partway(ps2);
        ps2.bus.write<u32>(channel, start | chain | tag_cnt);
        ps2.machine.run_until(ps2.machine.scheduler().now() + 10000 * ticks_per_ee_cycle);
        CHECK((ps2.bus.read<u32>(channel) & start) == 0);
        CHECK((ps2.bus.read<u32>(channel) >> 28) == 7); // It reached the END after the data
    }
    {
        // As a REF, the tag at TADR is the CNT again: its data is sent a second time before
        // the END, so the channel is still at it when the first lot would long have gone.
        Ps2 ps2 = make_ps2();
        stopped_partway(ps2);
        const u32 left = ps2.bus.read<u32>(channel + qwc);
        ps2.bus.write<u32>(channel, start | chain | tag_ref);
        ps2.machine.run_until(ps2.machine.scheduler().now() + (left + 8) * ticks_per_bus_cycle);
        CHECK((ps2.bus.read<u32>(channel) & start) != 0);
        CHECK((ps2.bus.read<u32>(channel) >> 28) == 1); // A CNT's data again
        ps2.machine.run_until(ps2.machine.scheduler().now() + 10000 * ticks_per_ee_cycle);
        CHECK((ps2.bus.read<u32>(channel) & start) == 0);
        CHECK((ps2.bus.read<u32>(channel) >> 28) == 7);
    }
}

TEST_CASE("the IPU's channel stops at a CALL or a RET, as a PS2's does") {
    // experiments/2026-12-02/ipu-chain/call.c: the tag is read and nothing of it sent.
    constexpr u32 d_ctrl = 0x1000E000;
    constexpr u32 d_stat = 0x1000E010;
    constexpr u32 channel = 0x1000B400;
    for (const u32 id : {5u, 6u}) {
        Ps2 ps2 = make_ps2();
        ps2.bus.write<u32>(0x1000, id << 28 | 1);
        ps2.bus.write<u32>(0x1004, 0x2000);
        ps2.bus.write<u32>(d_ctrl, 1);
        ps2.bus.write<u32>(channel + 0x20, 0);
        ps2.bus.write<u32>(channel + 0x30, 0x1000);
        ps2.bus.write<u32>(channel, 0x105);
        ps2.machine.run_until(ps2.machine.scheduler().now() + 1000 * ticks_per_ee_cycle);

        CHECK(ps2.bus.read<u32>(channel) == (id << 28 | 5));
        CHECK(ps2.bus.read<u32>(channel + 0x10) == 0x1010);
        CHECK(ps2.bus.read<u32>(channel + 0x20) == 1);
        CHECK(ps2.bus.read<u32>(channel + 0x30) == 0x1000);
        CHECK((ps2.bus.read<u32>(d_stat) & (1u << 4)) != 0);
    }
}

TEST_CASE("with its direction reversed, VIF1's channel reads a picture from the GS") {
    Ps2 ps2 = make_ps2();
    constexpr u32 d_ctrl = 0x1000E000;
    constexpr u32 channel = 0x10009000;
    constexpr u32 start = 0x100;
    constexpr u32 destination = 0x2000;
    u64 next = 1;

    ps2.dmac.gs_read = [&next] { return next++; };
    ps2.bus.write<u32>(d_ctrl, 1);
    ps2.bus.write<u32>(channel + 0x10, destination);
    ps2.bus.write<u32>(channel + 0x20, 2);
    ps2.bus.write<u32>(channel, start);
    ps2.machine.run_until(ps2.machine.scheduler().now() + 1000 * ticks_per_ee_cycle);

    CHECK((ps2.bus.read<u32>(channel) & start) == 0);
    CHECK(ps2.bus.read<u64>(destination) == 1);
    CHECK(ps2.bus.read<u64>(destination + 8) == 2);
    CHECK(ps2.bus.read<u64>(destination + 16) == 3);
}

TEST_CASE("a tag that carries VIFcodes waits for room, and none are lost") {
    Rig rig;
    constexpr u32 chain = 0x4;
    constexpr u32 transfer_tag = 1u << 6;
    constexpr u32 from_memory = 1;
    constexpr u32 vif1_fbrst = 0x10003C10;
    constexpr u32 start = 0x100;
    constexpr u32 channel = 0x10009000; // VIF1
    constexpr u32 packets = 9; // Eight tags and their data fill the FIFO, so the last one waits.
    constexpr u32 tags = 0x10000;
    constexpr u32 mark_command = 0x07000000;
    constexpr u32 tag_cnt = 1u << 28;
    constexpr u32 tag_end = 7u << 28;

    // Each tag holds a MARK in its upper half, then one quadword of NOPs. Losing the last tag
    // would leave MARK a step short.
    for (u32 i = 0; i < packets; ++i) {
        const u32 at = tags + i * 32;
        rig.ps2.bus.write<u32>(at, (i + 1 == packets ? tag_end : tag_cnt) | 1);
        rig.ps2.bus.write<u32>(at + 12, mark_command | (i + 1));
    }

    rig.ps2.bus.write<u32>(channel + 0x20, 0);
    rig.ps2.bus.write<u32>(channel + 0x30, tags);
    // Holding VIF1 fills its FIFO, so the last tag finds it full.
    rig.ps2.bus.write<u32>(vif1_fbrst, 1u << 1);
    rig.ps2.bus.write<u32>(channel, start | chain | transfer_tag | from_memory);
    rig.ps2.machine.run_until(rig.ps2.machine.scheduler().now() + 2000 * ticks_per_ee_cycle);

    rig.ps2.bus.write<u32>(vif1_fbrst, 1u << 3);
    rig.ps2.machine.run_until(rig.ps2.machine.scheduler().now() + 100000 * ticks_per_ee_cycle);

    CHECK((rig.ps2.bus.read<u32>(channel) & start) == 0);
    CHECK(rig.ps2.bus.read<u32>(0x10003C30) == packets);
}

namespace {

constexpr u32 from_scratchpad = 0x1000D000;
constexpr u32 d_rbsr = 0x1000E040;
constexpr u32 d_rbor = 0x1000E050;

void put_scratchpad(Ps2& ps2, u32 offset, const u128& value) {
    std::memcpy(ps2.ee.state().scratchpad.data() + offset, &value, sizeof(value));
}

void start_from_scratchpad(Ps2& ps2, u32 madr, u32 qwc, u32 sadr, u32 flags) {
    ps2.bus.write<u32>(from_scratchpad + 0x10, madr);
    ps2.bus.write<u32>(from_scratchpad + 0x20, qwc);
    ps2.bus.write<u32>(from_scratchpad + 0x80, sadr);
    ps2.bus.write<u32>(from_scratchpad, chcr_start | flags);
}

} // namespace

TEST_CASE("in chain mode, the scratchpad channel follows destination tags among its data") {
    Rig rig;
    // CNT sends one quadword to 0x3000, then END sends one to 0x4000 and stops.
    put_scratchpad(rig.ps2, 0x00, q(0, dma_tag(1, tag_cnt, 0x3000)));
    put_scratchpad(rig.ps2, 0x10, q(0, 0x1111));
    put_scratchpad(rig.ps2, 0x20, q(0, dma_tag(1, tag_end, 0x4000)));
    put_scratchpad(rig.ps2, 0x30, q(0, 0x2222));
    put_scratchpad(rig.ps2, 0x40, q(0, 0x3333)); // Past the end, so never sent

    start_from_scratchpad(rig.ps2, 0, 0, 0, chcr_chain);
    rig.run();

    CHECK(rig.ps2.bus.read<u32>(0x3000) == 0x1111);
    CHECK(rig.ps2.bus.read<u32>(0x4000) == 0x2222);
    CHECK(rig.ps2.bus.read<u32>(0x4010) == 0);
    CHECK((rig.ps2.bus.read<u32>(from_scratchpad) & chcr_start) == 0);
    CHECK(rig.ps2.bus.read<u32>(from_scratchpad + 0x80) == 0x40); // SADR past the last data
}

TEST_CASE("an MFIFO drain waits for the scratchpad channel, and wraps around the ring") {
    constexpr u32 ring_base = 0x200000;
    constexpr u32 ring_mask = 0x3F0; // A ring of 1 KB
    constexpr u32 near_top = ring_base + 0x3E0;
    constexpr u32 mfifo_gif = 3u << 2;
    constexpr u32 stat_mfifo_empty = 1u << 14;

    Rig rig;
    rig.ps2.bus.write<u32>(d_ctrl, 1 | mfifo_gif);
    rig.ps2.bus.write<u32>(d_rbsr, ring_mask);
    rig.ps2.bus.write<u32>(d_rbor, ring_base);

    // A chain for the GIF, two packets under CNT and END, starting two quadwords from the ring's
    // top, so the first packet's data wraps around to its bottom.
    const auto packet = [](u64 value) {
        return std::array{q(0xE, 1 | (u64{1} << 15) | (u64{1} << 60)), q(gs_register_test, value)};
    };
    put_scratchpad(rig.ps2, 0x00, q(0, dma_tag(2, tag_cnt)));
    put_scratchpad(rig.ps2, 0x10, packet(1)[0]);
    put_scratchpad(rig.ps2, 0x20, packet(1)[1]);
    put_scratchpad(rig.ps2, 0x30, q(0, dma_tag(2, tag_end)));
    put_scratchpad(rig.ps2, 0x40, packet(2)[0]);
    put_scratchpad(rig.ps2, 0x50, packet(2)[1]);

    // The scratchpad channel's write pointer starts where the GIF reads: the ring is empty.
    rig.ps2.bus.write<u32>(from_scratchpad + 0x10, near_top);
    rig.start_chain(near_top);
    rig.run();

    CHECK((rig.chcr() & chcr_start) != 0); // Waiting, not finished
    CHECK((rig.stat() & stat_mfifo_empty) != 0);
    CHECK(rig.gs_value() == 0);

    start_from_scratchpad(rig.ps2, near_top, 6, 0, 0);
    rig.run();

    CHECK(rig.ps2.bus.read<u32>(from_scratchpad + 0x10) == ring_base + 0x40); // Wrapped
    CHECK(rig.ps2.bus.read<u32>(ring_base) == 1); // The first packet's data, wrapped
    CHECK(rig.gs_value() == 2);
    CHECK((rig.chcr() & chcr_start) == 0);
}

TEST_CASE("a DMAC register access waits for the scratchpad channel feeding the MFIFO, up to a full "
          "ring") {
    // On a PS2 the access waits for it, as for any scratchpad transfer (ee_probe.c); but finished
    // past a full ring it would write over what the drain hasn't read, as Tekken Tag Tournament's
    // fighters showed by vanishing, so it stops there, one quadword short, as the source waits.
    constexpr u32 ring_base = 0x200000;
    constexpr u32 ring_mask = 0x3F0; // A ring of 64 quadwords
    constexpr u32 mfifo_vif1 = 2u << 2;
    constexpr u32 vif1_tadr = 0x10009030;

    Rig rig;
    rig.ps2.bus.write<u32>(d_ctrl, 1 | mfifo_vif1);
    rig.ps2.bus.write<u32>(d_rbsr, ring_mask);
    rig.ps2.bus.write<u32>(d_rbor, ring_base);
    rig.ps2.bus.write<u32>(vif1_tadr, ring_base); // The drain reads from the ring's start

    SECTION("a transfer that fits is done by the time the EE looks") {
        start_from_scratchpad(rig.ps2, ring_base, 48, 0, 0);
        CHECK(rig.ps2.bus.read<u32>(from_scratchpad + 0x20) == 0);
    }

    SECTION("one that doesn't stops where the ring is full, and waits for the drain") {
        for (u32 i = 0; i < 100; ++i) {
            put_scratchpad(rig.ps2, i * 16, q(0, 0x1000 + i));
        }
        start_from_scratchpad(rig.ps2, ring_base, 100, 0, 0);
        CHECK(rig.ps2.bus.read<u32>(from_scratchpad + 0x20) == 100 - 63);
        rig.run();
        CHECK(rig.ps2.bus.read<u32>(from_scratchpad + 0x20) == 100 - 63);
        CHECK(rig.ps2.bus.read<u32>(ring_base) == 0x1000); // Not written over
        CHECK(rig.ps2.bus.read<u32>(ring_base + 62 * 16) == 0x1000 + 62);
    }
}
