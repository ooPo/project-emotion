#include "machine/ps2.h"

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <initializer_list>
#include <utility>
#include <vector>

namespace {

constexpr u32 vif1_fifo = 0x10005000;
constexpr u32 vif1_stat = 0x10003C00;
constexpr u32 vif1_fbrst = 0x10003C10;
constexpr u32 vif1_err = 0x10003C20;
constexpr u32 vif1_mark = 0x10003C30;
constexpr u32 vif1_tops = 0x10003CC0;
constexpr u32 vif1_top = 0x10003CE0;
constexpr u32 vif1_row = 0x10003D00;

constexpr u32 code(u32 command, u32 number, u32 immediate) {
    return (command << 24) | (number << 16) | immediate;
}

constexpr u32 nop = 0;
constexpr u32 flag_end = 1u << 30;
constexpr u32 upper_nop = 0x000002FF;
constexpr u32 lower_nop = 0x8000033C;

struct Rig {
    // Sends words through the FIFO, four at a time.
    void send(std::initializer_list<u32> words) {
        std::vector<u32> padded{words};
        while (padded.size() % 4 != 0) {
            padded.push_back(nop);
        }

        for (std::size_t i = 0; i < padded.size(); i += 4) {
            u128 quadword;
            for (std::size_t lane = 0; lane < 4; ++lane) {
                quadword.words[lane] = padded[i + lane];
            }
            ps2.vif1.write(vif1_fifo, 16, quadword);
            run();
        }
    }

    void run() {
        now += 2'000 * ticks_per_ee_cycle;
        ps2.machine.run_until(now);
    }

    u32 data(u32 quadword, u32 lane) {
        return ps2.bus.read<u32>(VectorUnits::vu1_data_address + quadword * 16 + lane * 4);
    }

    Ps2 ps2 = make_ps2();
    Tick now = 0;
};

constexpr u32 stcycl = 0x01;
constexpr u32 base = 0x03;
constexpr u32 offset = 0x02;
constexpr u32 stmod = 0x05;
constexpr u32 mark = 0x07;
constexpr u32 mscal = 0x14;
constexpr u32 stmask = 0x20;
constexpr u32 strow = 0x30;
constexpr u32 mpg = 0x4A;
constexpr u32 direct = 0x50;
constexpr u32 unpack_s32 = 0x60;
constexpr u32 unpack_s16 = 0x61;
constexpr u32 unpack_v2_16 = 0x65;
constexpr u32 unpack_v4_32 = 0x6C;
constexpr u32 unpack_v4_8 = 0x6E;
constexpr u32 unpack_v4_5 = 0x6F;
constexpr u32 masked = 0x10;

constexpr u32 use_tops = 1u << 15;
constexpr u32 zero_extend = 1u << 14;

} // namespace

TEST_CASE("VIF: V4-32 unpacks whole quadwords") {
    Rig rig;

    rig.send({code(unpack_v4_32, 2, 3), 1, 2, 3, 4, 5, 6, 7, 8});

    CHECK(rig.data(3, 0) == 1);
    CHECK(rig.data(3, 3) == 4);
    CHECK(rig.data(4, 3) == 8);
}

TEST_CASE("VIF: S-32 copies one value to every field") {
    Rig rig;

    rig.send({code(unpack_s32, 1, 0), 0x55});

    CHECK(rig.data(0, 0) == 0x55);
    CHECK(rig.data(0, 3) == 0x55);
}

TEST_CASE("VIF: 16-bit data extends by sign, unless told otherwise") {
    Rig rig;

    rig.send({code(unpack_s16, 1, 0), 0xFFFE, code(unpack_s16, 1, 1 | zero_extend), 0xFFFE});

    CHECK(rig.data(0, 0) == 0xFFFFFFFE);
    CHECK(rig.data(1, 0) == 0xFFFE);
}

TEST_CASE("VIF: V2-16 fills X and Y, and repeats them in Z and W") {
    Rig rig;

    rig.send({code(unpack_v2_16, 1, 0), 0x00200010});

    CHECK(rig.data(0, 0) == 0x10);
    CHECK(rig.data(0, 1) == 0x20);
    CHECK(rig.data(0, 2) == 0x10); // As a PS2 does (scripts/vif-unpack-probe)
    CHECK(rig.data(0, 3) == 0x20);
}

TEST_CASE("VIF: V2-32 repeats X in Z, and W is 0 when Y is in the next 64 bits") {
    Rig rig;

    // The data starts in the second word of the quadword, so each vector's Y is in the next
    // 64 bits of the transfer.
    rig.send({code(0x64, 2, 0), 11, 22, 33, 44});

    CHECK(rig.data(0, 2) == 11);
    CHECK(rig.data(0, 3) == 0);
    CHECK(rig.data(1, 2) == 33);
    CHECK(rig.data(1, 3) == 0);
}

TEST_CASE("VIF: a V3's W is the next element, when it's in the same 64 bits as its Z") {
    Rig rig;

    // V3-16 from the second word on: the first vector's Z, halfword 2, shares 64 bits with
    // halfword 3; the second's, halfword 5, is the last of its 64 bits, so its W is 0.
    rig.send({code(0x69, 2, 0), 0x00020001, 0x00040003, 0x00060005, 0x00080007});

    CHECK(rig.data(0, 2) == 3);
    CHECK(rig.data(0, 3) == 4);
    CHECK(rig.data(1, 0) == 4);
    CHECK(rig.data(1, 2) == 6);
    CHECK(rig.data(1, 3) == 0);
}

TEST_CASE("VIF: V4-8 uses one byte for each field") {
    Rig rig;

    rig.send({code(unpack_v4_8, 1, 0 | zero_extend), 0x44332211});

    CHECK(rig.data(0, 0) == 0x11);
    CHECK(rig.data(0, 3) == 0x44);
}

TEST_CASE("VIF: V4-5 expands 5551 pixels") {
    Rig rig;

    rig.send({code(unpack_v4_5, 1, 0), 0x801F});

    CHECK(rig.data(0, 0) == 0xF8);
    CHECK(rig.data(0, 1) == 0);
    CHECK(rig.data(0, 3) == 0x80);
}

TEST_CASE("VIF: a stream with a padded end stays in step") {
    Rig rig;

    // Three halfwords take two words, so the next command must start right after them.
    rig.send({code(unpack_s16, 3, 0), 0x00020001, 0x00000003, code(unpack_s32, 1, 8), 0x99});

    CHECK(rig.data(2, 0) == 3);
    CHECK(rig.data(8, 0) == 0x99);
}

TEST_CASE("VIF: skipping leaves gaps") {
    Rig rig;

    rig.send({code(stcycl, 0, 0x0102), code(unpack_s32, 2, 0), 7, 8});

    CHECK(rig.data(0, 0) == 7);
    CHECK(rig.data(1, 0) == 0);
    CHECK(rig.data(2, 0) == 8);
}

TEST_CASE("VIF: filling reads less data than it writes, and fills from what comes next") {
    Rig rig;

    rig.send({code(strow, 0, 0), 0x70, 0x71, 0x72, 0x73, nop, nop, nop, code(stcycl, 0, 0x0201),
              code(unpack_s32, 2, 0), 7, code(unpack_s32, 1, 6), 9});

    // The filled vector is the next word of the stream, not taken, here the next code in the same
    // quadword, as a PS2 fills (scripts/vif-unpack-probe's fill suite); not the row.
    CHECK(rig.data(0, 0) == 7);
    CHECK(rig.data(1, 0) == code(unpack_s32, 1, 6));
    CHECK(rig.data(1, 3) == code(unpack_s32, 1, 6));
    CHECK(rig.data(6, 0) == 9);
}

// The next four are scripts/vif-unpack-probe's edges suite, which our console answered.
TEST_CASE("VIF: with a WL of 0 the first CL vectors are read and the rest filled") {
    Rig rig;

    rig.send({code(stcycl, 0, 0x0002), code(unpack_s32, 5, 0), 7, 8, 9, nop, nop, nop});

    CHECK(rig.data(0, 0) == 7);
    CHECK(rig.data(1, 0) == 8);
    for (u32 filled = 2; filled < 5; ++filled) {
        CHECK(rig.data(filled, 0) == 9); // The word after, looked at and not taken
    }
    CHECK(rig.ps2.vif1.read(0x10003C40, 4).words[0] == 0x0002); // CYCLE keeps the 0
}

TEST_CASE("VIF: with a CL of 0 every vector is filled, from the word after the code") {
    Rig rig;

    rig.send({nop, nop, code(stcycl, 0, 0x0300), code(unpack_s32, 3, 0), 5, nop, nop, nop});

    for (u32 filled = 0; filled < 3; ++filled) {
        CHECK(rig.data(filled, 0) == 5);
    }
}

TEST_CASE("VIF: NUM holds 256 on VIF1 when an UNPACK of 0 has no data, and 0 after a reset") {
    Rig rig;

    rig.send({nop, nop, nop, code(unpack_v4_32, 0, 0)});
    CHECK(rig.ps2.vif1.read(0x10003C60, 4).words[0] == 256);

    rig.ps2.vif1.write(0x10003C10, 4, u128{.words = {1, 0, 0, 0}}); // FBRST's reset
    CHECK(rig.ps2.vif1.read(0x10003C60, 4).words[0] == 0);
}

TEST_CASE("VIF: MSKPATH3 shows in GIF_STAT's M3P") {
    Rig rig;

    rig.send({code(0x06, 0, 0x8000), nop, nop, nop});
    CHECK((rig.ps2.bus.read<u32>(0x10003020) & 2) == 2);

    rig.send({code(0x06, 0, 0), nop, nop, nop});
    CHECK((rig.ps2.bus.read<u32>(0x10003020) & 2) == 0);
}

TEST_CASE("VIF: a mask chooses data, row, column or protection by field") {
    Rig rig;
    rig.ps2.bus.write<u32>(VectorUnits::vu1_data_address + 12, 0xABCD);

    rig.send({code(strow, 0, 0), 0x70, 0x71, 0x72, 0x73, code(stmask, 0, 0), 0b11'00'01'00,
              code(unpack_v4_32 | masked, 1, 0), 1, 2, 3, 4});

    CHECK(rig.data(0, 0) == 1);
    CHECK(rig.data(0, 1) == 0x71);
    CHECK(rig.data(0, 2) == 3);
    CHECK(rig.data(0, 3) == 0xABCD);
}

TEST_CASE("VIF: offset mode adds the row") {
    Rig rig;

    rig.send({code(strow, 0, 0), 10, 20, 30, 40, code(stmod, 0, 1), code(unpack_v4_32, 1, 0), 1, 2,
              3, 4});

    CHECK(rig.data(0, 0) == 11);
    CHECK(rig.ps2.vif1.read(vif1_row, 4).words[0] == 10);
}

TEST_CASE("VIF: accumulate mode updates the row") {
    Rig rig;

    rig.send({code(strow, 0, 0), 10, 20, 30, 40, code(stmod, 0, 2), code(unpack_v4_32, 1, 0), 1, 2,
              3, 4});

    CHECK(rig.data(0, 0) == 11);
    CHECK(rig.ps2.vif1.read(vif1_row, 4).words[0] == 11);
}

TEST_CASE("VIF: MPG uploads a program, and MSCAL runs it") {
    Rig rig;

    rig.send({code(mpg, 2, 4), (0x08u << 25) | (1u << 16) | 21, upper_nop | flag_end, lower_nop,
              upper_nop, code(mscal, 0, 4)});
    rig.run();

    CHECK(rig.ps2.vector_units.vu1().registers().vi[1] == 21);
}

TEST_CASE("VIF: MPG waits for a running program") {
    Rig rig;

    // A two-pair self-loop that ends on its own after ten thousand counts would be slow, so this
    // just checks the stall: the core is running, and the upload holds until it stops.
    rig.ps2.bus.write<u32>(VectorUnits::vu1_code_address, (0x20u << 25) | 0x7FF);
    rig.ps2.bus.write<u32>(VectorUnits::vu1_code_address + 4, upper_nop);
    rig.ps2.bus.write<u32>(VectorUnits::vu1_code_address + 8, lower_nop);
    rig.ps2.bus.write<u32>(VectorUnits::vu1_code_address + 12, upper_nop);
    rig.ps2.vu1_core.start(0);

    rig.send({code(mpg, 1, 8), 0x1234, 0x5678});

    CHECK(rig.ps2.bus.read<u32>(VectorUnits::vu1_code_address + 64) == 0);
    CHECK(rig.ps2.vu1_core.running());
}

TEST_CASE("VIF: double buffering swaps TOPS on each start") {
    Rig rig;

    rig.send({code(base, 0, 0x10), code(offset, 0, 0x20)});
    CHECK(rig.ps2.vif1.read(vif1_tops, 4).words[0] == 0x10);

    rig.ps2.bus.write<u32>(VectorUnits::vu1_code_address, lower_nop);
    rig.ps2.bus.write<u32>(VectorUnits::vu1_code_address + 4, upper_nop | flag_end);

    rig.send({code(mscal, 0, 0)});
    rig.run();
    CHECK(rig.ps2.vif1.read(vif1_top, 4).words[0] == 0x10);
    CHECK(rig.ps2.vif1.read(vif1_tops, 4).words[0] == 0x30);

    rig.send({code(mscal, 0, 0)});
    rig.run();
    CHECK(rig.ps2.vif1.read(vif1_top, 4).words[0] == 0x30);
    CHECK(rig.ps2.vif1.read(vif1_tops, 4).words[0] == 0x10);
}

TEST_CASE("VIF: UNPACK can add TOPS to its address") {
    Rig rig;

    rig.send({code(base, 0, 0x10), code(offset, 0, 0x20), code(unpack_s32, 1, 2 | use_tops), 5});

    CHECK(rig.data(0x12, 0) == 5);
}

TEST_CASE("VIF: DIRECT passes data to the GIF on PATH2") {
    Rig rig;
    std::vector<std::pair<u8, u64>> writes;
    rig.ps2.gif.on_gs_write = [&](u8 address, u64 value) { writes.emplace_back(address, value); };
    rig.ps2.gif.on_gs_writes = {}; // One at a time, to the callback above

    rig.send(
        {nop, nop, nop, code(direct, 0, 2), 0x00008001, 0x10000000, 0xE, 0, 0x1234, 0, 0x42, 0});
    rig.run();

    REQUIRE(writes.size() == 1);
    CHECK(writes[0].first == 0x42);
    CHECK(writes[0].second == 0x1234);
}

TEST_CASE("VIF: MARK sets the register and a flag the EE clears") {
    Rig rig;

    rig.send({code(mark, 0, 0x77)});

    CHECK(rig.ps2.vif1.read(vif1_mark, 4).words[0] == 0x77);
    CHECK((rig.ps2.vif1.read(vif1_stat, 4).words[0] & (1u << 6)) != 0);

    rig.ps2.vif1.write(vif1_mark, 4, u128{});
    CHECK((rig.ps2.vif1.read(vif1_stat, 4).words[0] & (1u << 6)) == 0);
}

TEST_CASE("VIF: the interrupt bit stalls until cancelled") {
    Rig rig;
    int interrupts = 0;
    rig.ps2.vif1.on_interrupt = [&] { ++interrupts; };

    rig.send({code(0x80, 0, 0), code(mark, 0, 5)});

    CHECK(interrupts == 1);
    CHECK(rig.ps2.vif1.read(vif1_mark, 4).words[0] == 0);

    u128 cancel{};
    cancel.words[0] = 1u << 3;
    rig.ps2.vif1.write(vif1_fbrst, 4, cancel);
    rig.run();

    CHECK(rig.ps2.vif1.read(vif1_mark, 4).words[0] == 5);
}

TEST_CASE("VIF: a MARK's interrupt bit raises the interrupt without stalling") {
    Rig rig;
    int interrupts = 0;
    rig.ps2.vif1.on_interrupt = [&] { ++interrupts; };

    rig.send({code(0x80 | mark, 0, 4), code(mark, 0, 5)});

    CHECK(interrupts == 1);
    CHECK(rig.ps2.vif1.read(vif1_mark, 4).words[0] == 5);
    const u32 stat = rig.ps2.vif1.read(vif1_stat, 4).words[0];
    CHECK((stat & (1u << 11)) != 0); // INT
    CHECK((stat & (1u << 10)) == 0); // not VIS
}

TEST_CASE("VIF: ERR can mask the interrupt stall") {
    Rig rig;
    u128 mask{};
    mask.words[0] = 1;
    rig.ps2.vif1.write(vif1_err, 4, mask);

    rig.send({code(0x80, 0, 0), code(mark, 0, 5)});

    CHECK(rig.ps2.vif1.read(vif1_mark, 4).words[0] == 5);
}

TEST_CASE("VIF: DMA delivers VIFcodes, and a chain's tag can carry two") {
    Rig rig;
    rig.ps2.bus.write<u32>(0x1000E000, 1);

    // An END tag with TTE: the upper half of the tag holds the first two VIFcodes.
    rig.ps2.bus.write<u32>(0x1000, 0x70000002);
    rig.ps2.bus.write<u32>(0x1008, nop);
    rig.ps2.bus.write<u32>(0x100C, code(unpack_v4_32, 2, 5));
    for (u32 i = 0; i < 8; ++i) {
        rig.ps2.bus.write<u32>(0x1010 + i * 4, i + 1);
    }

    rig.ps2.bus.write<u32>(0x10009030, 0x1000);
    rig.ps2.bus.write<u32>(0x10009000, 0x145);
    rig.run();

    CHECK(rig.data(5, 0) == 1);
    CHECK(rig.data(6, 3) == 8);
}

TEST_CASE("VIF: a fill that finds the FIFO empty fills from the last data read, as a PS2's does") {
    // experiments/2026-12-02/vif-fill/edge.py's "V4-32 behind 13 NOPs": the fourth vector read
    // ends the DMA's first burst of 8 quadwords, and the vector filled behind it is that
    // vector's z and w, where the one before it, with its look-ahead in hand, is the next
    // vector's x and y.
    Rig rig;
    rig.ps2.bus.write<u32>(0x1000E000, 1);

    std::vector<u32> words(13, nop);
    words.push_back(code(0x05, 0, 0));          // STMOD
    words.push_back(code(0x01, 0, 1 | 2 << 8)); // STCYCL: CL 1 of WL 2
    words.push_back(code(unpack_v4_32, 12, 0)); // Six vectors read, six filled
    for (u32 word = 0; word < 24; ++word) {
        words.push_back(0x100 + word);
    }
    words.resize(48, nop);
    for (u32 i = 0; i < words.size(); ++i) {
        rig.ps2.bus.write<u32>(0x1000 + i * 4, words[i]);
    }
    rig.ps2.bus.write<u32>(0x10009010, 0x1000);
    rig.ps2.bus.write<u32>(0x10009020, static_cast<u32>(words.size() / 4));
    rig.ps2.bus.write<u32>(0x10009000, 0x101);
    rig.run();

    CHECK(rig.data(5, 0) == 0x10C); // Behind the third vector: the fourth's x and y
    CHECK(rig.data(5, 1) == 0x10D);
    CHECK(rig.data(6, 0) == 0x10C); // The fourth vector itself
    CHECK(rig.data(7, 0) == 0x10E); // Behind it, starved: its own z and w
    CHECK(rig.data(7, 1) == 0x10F);
    CHECK(rig.data(7, 2) == 0x10E);
    CHECK(rig.data(9, 0) == 0x114); // And fed again behind the fifth
}

TEST_CASE("VIF: the registers share a page with the GIF's") {
    Rig rig;

    rig.ps2.bus.write<u32>(vif1_mark, 0x12);

    CHECK(rig.ps2.bus.read<u32>(vif1_mark) == 0x12);
}

TEST_CASE("VIF: VIF0 stops with ER1 at a code only VIF1 has") {
    Rig rig;
    constexpr u32 vif0_fifo = 0x10004000;
    constexpr u32 vif0_stat = 0x10003800;
    constexpr u32 vif0_fbrst = 0x10003810;
    constexpr u32 vif0_mark = 0x10003830;
    constexpr u32 vif0_code = 0x10003880;
    constexpr u32 vif0_base = 0x100038A0;

    u128 quadword{};
    quadword.words[0] = code(base, 0, 0x20);
    quadword.words[1] = code(mark, 0, 5);
    rig.ps2.vif0.write(vif0_fifo, 16, quadword);
    rig.run();

    const u32 stat = rig.ps2.vif0.read(vif0_stat, 4).words[0];
    CHECK((stat & (1u << 13)) != 0); // ER1
    CHECK((stat & 3) == 2);
    CHECK(rig.ps2.vif0.read(vif0_mark, 4).words[0] == 0);
    CHECK(rig.ps2.vif0.read(vif0_code, 4).words[0] == code(base, 0, 0x20));
    CHECK(rig.ps2.vif0.read(vif0_base, 4).words[0] == 0);

    // Cancelled, it goes on after the code.
    u128 cancel{};
    cancel.words[0] = 1u << 3;
    rig.ps2.vif0.write(vif0_fbrst, 4, cancel);
    rig.run();
    CHECK(rig.ps2.vif0.read(vif0_mark, 4).words[0] == 5);
}

TEST_CASE("VIF: VPU_STAT's bit 7 shows VIF0 working, until VU0's busy bit takes over") {
    // As scripts/vpu-stat-probe measured: Katamari Damacy waits on VPU_STAT & 0x83 before it
    // reads what VU0's program left, so there must be no moment of 0 between the two.
    Rig rig;
    constexpr u32 vif0_fifo = 0x10004000;
    constexpr u32 vpu_stat = 29;
    constexpr u32 vif0_working = 1u << 7;
    constexpr u32 vu0_busy = 1u << 0;
    const auto stat = [&] { return rig.ps2.vector_units.read_control(vpu_stat); };

    // A program that runs for a while, then ends.
    for (u32 i = 0; i < 64; ++i) {
        rig.ps2.bus.write<u32>(VectorUnits::vu0_code_address + i * 8, lower_nop);
        rig.ps2.bus.write<u32>(VectorUnits::vu0_code_address + i * 8 + 4,
                               i == 62 ? upper_nop | flag_end : upper_nop);
    }
    CHECK(stat() == 0);

    // An UNPACK of two quadwords, its data still to come.
    u128 header{};
    header.words[2] = code(stcycl, 0, 0x0101);
    header.words[3] = code(unpack_v4_32, 2, 0);
    rig.ps2.vif0.write(vif0_fifo, 16, header);
    rig.run();
    CHECK((stat() & vif0_working) != 0);

    // The data and an MSCAL: from here VPU_STAT never reads 0 until the program ends.
    u128 data{};
    rig.ps2.vif0.write(vif0_fifo, 16, data);
    rig.ps2.vif0.write(vif0_fifo, 16, data);
    u128 call{};
    call.words[0] = code(mscal, 0, 0);
    rig.ps2.vif0.write(vif0_fifo, 16, call);
    bool gap = false;
    bool ran = false;
    for (u32 cycle = 0; cycle < 2'000; ++cycle) {
        rig.now += ticks_per_ee_cycle;
        rig.ps2.machine.run_until(rig.now);
        const u32 value = stat();
        ran = ran || (value & vu0_busy) != 0;
        if (!ran && (value & (vif0_working | vu0_busy)) == 0) {
            gap = true;
        }
    }
    CHECK(ran);
    CHECK_FALSE(gap);
    CHECK(stat() == 0);
}

// An UNPACK behind an MSCAL, its one vector written to a cell the program loads on chosen cycles:
// which loads see it says when it landed. A vector lands two cycles after its data, whatever the
// format, and not while the program loads on every cycle, as a PS2's doesn't
// (experiments/2026-12-04/vif-joint, docs/hardware/vif-hardware.md).
TEST_CASE("VIF: a write takes two cycles, and waits for the program's loads") {
    constexpr u32 cell = 0x40;
    constexpr u32 pairs = 16;
    const auto lq = [](u32 ft) { return (0xFu << 21) | (ft << 16) | cell; };

    // Returns the first cycle of the program whose load saw the write, with loads on `loads`.
    const auto first_seen = [&](std::initializer_list<u32> loads, u32 unpack, u32 extra) {
        Rig rig;
        u32 at = VectorUnits::vu1_code_address;
        for (u32 pair = 0; pair < pairs; ++pair, at += 8) {
            const bool loading = std::ranges::find(loads, pair) != loads.end();
            rig.ps2.bus.write<u32>(at, loading ? lq(pair + 1) : lower_nop);
            rig.ps2.bus.write<u32>(at + 4, upper_nop | (pair == pairs - 2 ? flag_end : 0));
        }
        std::vector<u32> words{code(mscal, 0, 0), code(unpack, 1, cell), 7};
        words.insert(words.end(), extra, 0);
        while (words.size() % 4 != 0) {
            words.push_back(nop);
        }
        for (std::size_t i = 0; i < words.size(); i += 4) {
            u128 quadword;
            std::copy_n(words.begin() + static_cast<std::ptrdiff_t>(i), 4, quadword.words.begin());
            rig.ps2.vif1.write(vif1_fifo, 16, quadword);
        }
        rig.run();
        REQUIRE(rig.data(cell, 0) == 7);
        for (const u32 pair : loads) {
            if (rig.ps2.vector_units.vu1().registers().vf[pair + 1][0] == 7) {
                return pair;
            }
        }
        return pairs;
    };

    // The MSCAL is taken at 0 and the program's first cycle is at 4; the code is taken at 1,
    // the data at 3, and the write lands at 5: the load on cycle 1 is the first to see it.
    CHECK(first_seen({0, 2, 4, 6, 8}, unpack_s32, 0) == 2);
    CHECK(first_seen({1, 3, 5, 7, 9}, unpack_s32, 0) == 1);
    // A vector of four words takes no longer than one of one.
    CHECK(first_seen({1, 3, 5, 7, 9}, unpack_v4_32, 3) == 1);
    // Loads on every cycle hold it until the first cycle without one.
    CHECK(first_seen({0, 1, 2, 3, 4, 5, 6, 7, 9}, unpack_s32, 0) == 9);
    CHECK(first_seen({0, 1, 2, 3, 5, 6}, unpack_s32, 0) == 5);
}

// A span (docs/granularity.md, C7, stage 4) runs each program at its MSCAL and goes on in the same
// event. What VIF1 and VU1 leave behind, and the cycle the last program ends at, are as they are
// an event at a time.
TEST_CASE("VIF: a span leaves what an event at a time does, and ends when it does") {
    constexpr u32 programs = 5;
    constexpr u32 iaddiu_vi1_vi1_1 = (0x08u << 25) | (1u << 16) | (1u << 11) | 1;

    struct Outcome {
        u32 counted;
        std::vector<u32> data;
        u32 tops;
        u32 mark;
        u32 ended_at;
        bool operator==(const Outcome&) const = default;
    };
    const auto run = [&](u32 span_cycles, u32 idle_pairs) {
        Rig rig;
        // Realtime's steps, which a span is a licence beside: VU1 caught up once an event.
        const Granularity steps = RealtimeLicences{}.granularity;
        rig.ps2.vif1.set_granularity(steps.vif1_words, steps.vu1_catch_up_each_word);
        rig.ps2.vu1_core.set_granularity(steps.vu1_burst_cycles, steps.path1_quadwords);
        rig.ps2.vif1.unpack_in_bulk(true);
        rig.ps2.vif1.set_span(span_cycles);
        rig.send({code(base, 0, 0x10), code(offset, 0, 0x20)});
        // A program that counts in VI1, after some pairs of nothing, so that it takes a while.
        u32 at = VectorUnits::vu1_code_address;
        for (u32 pair = 0; pair < idle_pairs; ++pair, at += 8) {
            rig.ps2.bus.write<u32>(at, lower_nop);
            rig.ps2.bus.write<u32>(at + 4, upper_nop);
        }
        rig.ps2.bus.write<u32>(at, iaddiu_vi1_vi1_1);
        rig.ps2.bus.write<u32>(at + 4, upper_nop | flag_end);
        rig.ps2.bus.write<u32>(at + 8, lower_nop);
        rig.ps2.bus.write<u32>(at + 12, upper_nop);

        // The whole list in the FIFO at once: data unpacked at TOPS and a program run, five
        // times, then a MARK.
        for (u32 program = 0; program < programs; ++program) {
            u128 first;
            first.words = {code(stcycl, 0, 0x0101), code(unpack_v4_32, 1, use_tops), 100 + program,
                           200 + program};
            u128 second;
            second.words = {300 + program, 400 + program, code(mscal, 0, 0), nop};
            rig.ps2.vif1.write(vif1_fifo, 16, first);
            rig.ps2.vif1.write(vif1_fifo, 16, second);
        }
        u128 last;
        // A MARK, which doesn't wait for the program: nothing after the last MSCAL takes its
        // end up, so that it ends by its event, when it would have.
        last.words = {code(mark, 0, 0x1234), nop, nop, nop};
        rig.ps2.vif1.write(vif1_fifo, 16, last);

        u32 ended_at = 0;
        for (u32 cycle = 1; cycle <= 4'000; ++cycle) {
            rig.now += ticks_per_ee_cycle;
            rig.ps2.machine.run_until(rig.now);
            if (rig.ps2.vu1_core.running()) {
                ended_at = cycle + 1;
            }
        }
        Outcome outcome{.counted = rig.ps2.vector_units.vu1().registers().vi[1],
                        .data = {},
                        .tops = rig.ps2.vif1.read(vif1_tops, 4).words[0],
                        .mark = rig.ps2.vif1.read(vif1_mark, 4).words[0],
                        .ended_at = ended_at};
        for (u32 quadword : {0x10u, 0x30u}) {
            for (u32 lane = 0; lane < 4; ++lane) {
                outcome.data.push_back(rig.data(quadword, lane));
            }
        }
        return outcome;
    };

    for (const u32 idle_pairs : {1u, 40u, 300u}) {
        CAPTURE(idle_pairs);
        const Outcome stepped = run(0, idle_pairs);
        CHECK(stepped.counted == programs);
        CHECK(stepped.mark == 0x1234);
        CHECK(stepped.ended_at > idle_pairs * programs);
        CHECK(run(4096, idle_pairs) == stepped);
        CHECK(run(64, idle_pairs) == stepped); // A span shorter than a program
    }

    // A program over before VIF1 has read as far as the next MSCAL: an event at a time, the
    // pump has run ahead to that MSCAL, found the program still running, and is woken at its
    // end, before the time the MSCAL's word was read at. A span starts the next at that word's
    // time, which may be later, by less than a cycle a program. Everything else is the same.
    const Outcome stepped = run(0, 0);
    Outcome spanned = run(4096, 0);
    CHECK(spanned.ended_at >= stepped.ended_at);
    CHECK(spanned.ended_at <= stepped.ended_at + programs);
    spanned.ended_at = stepped.ended_at;
    CHECK(spanned == stepped);
}

// In a span an UNPACK whose data has all arrived is done in one piece (Vif::unpack_whole). It
// leaves VU1's memory and VIF1 as the words one by one do, for every plain format, wherever in
// a quadword it starts, with the row added or not, and with a cycle that skips.
TEST_CASE("VIF: an UNPACK done whole leaves what its words one by one do") {
    constexpr u32 vif1_code = 0x10003C80;
    constexpr u32 vif1_num = 0x10003C60;
    constexpr u32 stmod_code = 0x05;
    constexpr u32 strow_code = 0x30;

    struct Outcome {
        std::vector<u32> memory;
        u32 code;
        u32 num;
        std::array<u32, 4> row;
        bool operator==(const Outcome&) const = default;
    };
    const auto run = [&](u32 span_cycles, const std::vector<u32>& words) {
        Rig rig;
        const Granularity steps = RealtimeLicences{}.granularity;
        rig.ps2.vif1.set_granularity(steps.vif1_words, steps.vu1_catch_up_each_word);
        rig.ps2.vif1.unpack_in_bulk(true);
        rig.ps2.vif1.set_span(span_cycles);
        // Twelve quadwords at a time, so that some UNPACKs have all their data there and some
        // are cut across two arrivals.
        for (std::size_t at = 0; at < words.size(); at += 48) {
            for (std::size_t i = at; i < std::min(words.size(), at + 48); i += 4) {
                u128 quadword;
                quadword.words = {words[i], words[i + 1], words[i + 2], words[i + 3]};
                rig.ps2.vif1.write(vif1_fifo, 16, quadword);
            }
            rig.run();
        }
        Outcome outcome{{},
                        rig.ps2.vif1.read(vif1_code, 4).words[0],
                        rig.ps2.vif1.read(vif1_num, 4).words[0],
                        {}};
        for (u32 quadword = 0; quadword < 0x180; ++quadword) {
            for (u32 lane = 0; lane < 4; ++lane) {
                outcome.memory.push_back(rig.data(quadword, lane));
            }
        }
        for (u32 lane = 0; lane < 4; ++lane) {
            outcome.row[lane] = rig.ps2.vif1.read(vif1_row + lane * 0x10, 4).words[0];
        }
        return outcome;
    };

    u32 seed = 0x2545F491;
    const auto random = [&] {
        seed ^= seed << 13;
        seed ^= seed >> 17;
        seed ^= seed << 5;
        return seed;
    };
    u32 lists = 0;
    for (const u32 cycle : {0x0101u, 0x0104u, 0x0202u, 0x0201u}) { // The last fills
        for (const u32 mode : {0u, 1u, 2u}) {
            std::vector<u32> words = {
                code(strow_code, 0, 0),   0x1000, 0x2000, 0x3000, 0x4000, code(stcycl, 0, cycle),
                code(stmod_code, 0, mode)};
            u32 address = 0;
            // Every format but the masked ones, signed and not, with some V4-5s and masked
            // ones among them, which go the usual way.
            for (u32 format = 0x60; format <= 0x6F; ++format) {
                for (const u32 flags : {0u, zero_extend}) {
                    const u32 command = random() % 8 == 0 ? format | masked : format;
                    const u32 count = 1 + random() % 9;
                    const u32 components = ((format >> 2) & 3) + 1;
                    const u32 bits_each = std::array<u32, 4>{32, 16, 8, 5}[format & 3];
                    const u32 bits_all = (format & 3) == 3 ? 16 : components * bits_each;
                    words.push_back(code(command, count, address | flags));
                    for (u32 i = 0; i < (count * bits_all + 31) / 32; ++i) {
                        words.push_back(random());
                    }
                    address += count * 4;
                    // And somewhere else in the next quadword.
                    for (u32 i = random() % 3; i > 0; --i) {
                        words.push_back(nop);
                    }
                }
            }
            while (words.size() % 4 != 0) {
                words.push_back(nop);
            }
            CAPTURE(cycle, mode);
            const Outcome stepped = run(0, words);
            CHECK(run(4096, words) == stepped);
            ++lists;
        }
    }
    CHECK(lists == 12);
}

TEST_CASE("VIF: a DIRECT's data taken as runs gives the GS what its words one by one do") {
    struct Outcome {
        std::vector<std::pair<u32, u64>> sent; // Register writes, and image data as 0x100
        u32 stat;
        bool operator==(const Outcome&) const = default;
    };
    u32 longest_run = 0;
    const auto run = [&](u32 span_cycles, const std::vector<u32>& words, std::size_t each) {
        Rig rig;
        Outcome outcome;
        Gif& gif = rig.ps2.gif;
        gif.on_gs_write = [&](u8 address, u64 value) { outcome.sent.emplace_back(address, value); };
        gif.on_gs_writes = {};
        gif.on_gs_image = [&](std::span<const u128> quadwords) {
            for (const u128& quadword : quadwords) {
                outcome.sent.emplace_back(0x100, quadword.dwords[0]);
                outcome.sent.emplace_back(0x100, quadword.dwords[1]);
            }
        };
        const Granularity steps = RealtimeLicences{}.granularity;
        rig.ps2.vif1.set_granularity(steps.vif1_words, steps.vu1_catch_up_each_word);
        rig.ps2.vif1.unpack_in_bulk(true);
        rig.ps2.vif1.set_span(span_cycles);
        if (span_cycles != 0) {
            rig.ps2.vif1.direct_to_gif = [&gif](const u128& quadword) {
                return gif.take_directly(Gif::path2, quadword);
            };
            rig.ps2.vif1.direct_sent = [&gif] { gif.send_writes(); };
            rig.ps2.vif1.direct_can_run_to_gif = [&gif] {
                return gif.can_take_directly(Gif::path2);
            };
            rig.ps2.vif1.direct_run_to_gif = [&](std::span<const u128> quadwords) {
                longest_run = std::max(longest_run, static_cast<u32>(quadwords.size()));
                gif.take_run_directly(Gif::path2, quadwords);
            };
        }
        for (std::size_t at = 0; at < words.size(); at += each * 4) {
            for (std::size_t i = at; i < std::min(words.size(), at + each * 4); i += 4) {
                u128 quadword;
                quadword.words = {words[i], words[i + 1], words[i + 2], words[i + 3]};
                rig.ps2.vif1.write(vif1_fifo, 16, quadword);
            }
            rig.run();
        }
        outcome.stat = rig.ps2.vif1.read(vif1_stat, 4).words[0];
        return outcome;
    };

    // One DIRECT of a register write, an IMAGE packet of twenty quadwords, and a register
    // write; then a second DIRECT, and a MARK to show the commands after are still read.
    constexpr u32 image_quadwords = 20;
    std::vector<u32> words = {nop, nop, nop, code(direct, 0, 2 + 1 + image_quadwords + 2)};
    const auto write = [&](u32 address, u32 value) {
        words.insert(words.end(), {0x00008001, 0x10000000, 0xE, 0, value, 0, address, 0});
    };
    write(0x42, 0x1234);
    words.insert(words.end(), {0x8000 | image_quadwords, 0x08000000, 0, 0});
    for (u32 i = 0; i < image_quadwords * 4; ++i) {
        words.push_back(0xA0000000 + i);
    }
    write(0x43, 0x5678);
    words.insert(words.end(), {nop, nop, nop, code(direct, 0, 2)});
    write(0x44, 0x9ABC);
    words.insert(words.end(), {code(mark, 0, 0x77), nop, nop, nop});

    // All there at once, and cut across arrivals in the image's middle.
    for (const std::size_t each : {64u, 12u, 5u}) {
        const Outcome by_words = run(0, words, each);
        longest_run = 0;
        const Outcome by_runs = run(4096, words, each);
        CHECK(by_words.sent.size() == 3 + image_quadwords * 2);
        CHECK(by_runs == by_words);
        CHECK(longest_run > 1);
    }
}
