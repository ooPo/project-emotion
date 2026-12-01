#include "ee/ee_mmi.h"

#include <array>
#include <catch2/catch_test_macros.hpp>

// Expected values come from the Operation sections of the EE Core Instruction Set Manual.

namespace {

constexpr u32 rs_reg = 1;
constexpr u32 rt_reg = 2;
constexpr u32 rd_reg = 3;

u128 q(u64 high, u64 low) {
    u128 value{};
    value.dwords = {low, high};
    return value;
}

u128 w(u32 w3, u32 w2, u32 w1, u32 w0) {
    u128 value{};
    value.words = {w0, w1, w2, w3};
    return value;
}

u128 h(u16 h7, u16 h6, u16 h5, u16 h4, u16 h3, u16 h2, u16 h1, u16 h0) {
    u128 value{};
    value.halves = {h0, h1, h2, h3, h4, h5, h6, h7};
    return value;
}

bool same(const u128& a, const u128& b) {
    return a.dwords == b.dwords;
}

// Runs one operation, with the sa field as given.
u128 run(EeOp op, const u128& rs, const u128& rt, EeState& state, u32 sa = 0) {
    state.gpr[rs_reg] = rs;
    state.gpr[rt_reg] = rt;
    execute_ee_mmi(state, op, {(rs_reg << 21) | (rt_reg << 16) | (rd_reg << 11) | (sa << 6)});
    return state.gpr[rd_reg];
}

u128 run(EeOp op, const u128& rs, const u128& rt, u32 sa = 0) {
    EeState state;
    return run(op, rs, rt, state, sa);
}

const u128 words_a = w(0x44444444, 0x33333333, 0x22222222, 0x11111111);
const u128 words_b = w(0x88888888, 0x77777777, 0x66666666, 0x55555555);
const u128 halves_a = h(7, 6, 5, 4, 3, 2, 1, 0);
const u128 halves_b = h(0x17, 0x16, 0x15, 0x14, 0x13, 0x12, 0x11, 0x10);

} // namespace

TEST_CASE("madd accumulates into HI and LO, and rd") {
    EeState state;
    state.hi.dwords[0] = 1;
    state.lo.dwords[0] = 0xFFFFFFFF;

    const u128 result = run(EeOp::Madd, q(0, 2), q(0, 3), state);

    CHECK(state.lo.dwords[0] == 5);
    CHECK(state.hi.dwords[0] == 2);
    CHECK(result.dwords[0] == 5);
}

TEST_CASE("maddu treats operands as unsigned") {
    EeState state;

    run(EeOp::Maddu, q(0, 0xFFFFFFFF), q(0, 2), state);

    CHECK(state.lo.dwords[0] == 0xFFFFFFFFFFFFFFFE);
    CHECK(state.hi.dwords[0] == 1);
}

TEST_CASE("pipeline 1 uses the upper halves of HI and LO") {
    EeState state;
    state.lo.dwords[0] = 0x1234;
    state.hi.dwords[0] = 0x5678;

    SECTION("mult1") {
        run(EeOp::Mult1, q(0, 0xFFFFFFFE), q(0, 3), state);
        CHECK(state.lo.dwords[1] == 0xFFFFFFFFFFFFFFFA);
        CHECK(state.hi.dwords[1] == 0xFFFFFFFFFFFFFFFF);
    }
    SECTION("multu1") {
        run(EeOp::Multu1, q(0, 0xFFFFFFFF), q(0, 2), state);
        CHECK(state.hi.dwords[1] == 1);
    }
    SECTION("div1") {
        run(EeOp::Div1, q(0, 1000), q(0, 30), state);
        CHECK(state.lo.dwords[1] == 33);
        CHECK(state.hi.dwords[1] == 10);
    }
    SECTION("divu1") {
        run(EeOp::Divu1, q(0, 0xFFFFFFFF), q(0, 2), state);
        CHECK(state.lo.dwords[1] == 0x7FFFFFFF);
        CHECK(state.hi.dwords[1] == 1);
    }
    SECTION("madd1") {
        state.lo.dwords[1] = 4;
        run(EeOp::Madd1, q(0, 2), q(0, 3), state);
        CHECK(state.lo.dwords[1] == 10);
    }
    SECTION("maddu1") {
        state.lo.dwords[1] = 4;
        run(EeOp::Maddu1, q(0, 2), q(0, 3), state);
        CHECK(state.lo.dwords[1] == 10);
    }

    CHECK(state.lo.dwords[0] == 0x1234);
    CHECK(state.hi.dwords[0] == 0x5678);
}

TEST_CASE("moves reach the upper halves") {
    EeState state;

    run(EeOp::Mthi1, q(0, 0xAA), q(0, 0), state);
    run(EeOp::Mtlo1, q(0, 0xBB), q(0, 0), state);
    CHECK(state.hi.dwords[1] == 0xAA);
    CHECK(state.lo.dwords[1] == 0xBB);

    CHECK(run(EeOp::Mfhi1, q(0, 0), q(0, 0), state).dwords[0] == 0xAA);
    CHECK(run(EeOp::Mflo1, q(0, 0), q(0, 0), state).dwords[0] == 0xBB);
}

TEST_CASE("plzcw matches the manual's example") {
    const u128 result = run(EeOp::Plzcw, q(0, 0x000FFF0FFF0FF00F), q(0, 0));

    CHECK(result.dwords[0] == 0x0000000B00000007);
}

TEST_CASE("plzcw counts leading ones too") {
    CHECK(run(EeOp::Plzcw, q(0, 0), q(0, 0)).dwords[0] == 0x0000001F0000001F);
    CHECK(run(EeOp::Plzcw, q(0, 0xFFFFFFFF7FFFFFFF), q(0, 0)).dwords[0] == 0x0000001F00000000);
}

TEST_CASE("shifts work per lane") {
    const u128 value = h(0x8001, 0, 0, 0, 0, 0, 0, 0x8001);

    CHECK(same(run(EeOp::Psllh, q(0, 0), value, 1), h(0x0002, 0, 0, 0, 0, 0, 0, 0x0002)));
    CHECK(same(run(EeOp::Psrlh, q(0, 0), value, 1), h(0x4000, 0, 0, 0, 0, 0, 0, 0x4000)));
    CHECK(same(run(EeOp::Psrah, q(0, 0), value, 1), h(0xC000, 0, 0, 0, 0, 0, 0, 0xC000)));

    const u128 words = w(0x80000001, 0, 0, 0x80000001);

    CHECK(same(run(EeOp::Psllw, q(0, 0), words, 1), w(2, 0, 0, 2)));
    CHECK(same(run(EeOp::Psrlw, q(0, 0), words, 1), w(0x40000000, 0, 0, 0x40000000)));
    CHECK(same(run(EeOp::Psraw, q(0, 0), words, 1), w(0xC0000000, 0, 0, 0xC0000000)));
}

TEST_CASE("halfword shifts use four bits of sa") {
    CHECK(same(run(EeOp::Psllh, q(0, 0), h(0, 0, 0, 0, 0, 0, 0, 1), 0x11),
               h(0, 0, 0, 0, 0, 0, 0, 2)));
}

TEST_CASE("variable word shifts use lanes 0 and 2 and sign-extend") {
    const u128 rs = q(32 + 1, 33);
    const u128 rt = w(0, 0x40000000, 0, 0x80000000);

    CHECK(same(run(EeOp::Psllvw, rs, rt), q(0xFFFFFFFF80000000, 0)));
    CHECK(same(run(EeOp::Psrlvw, rs, rt), q(0x20000000, 0x40000000)));
    CHECK(same(run(EeOp::Psravw, rs, rt), q(0x20000000, 0xFFFFFFFFC0000000)));
}

TEST_CASE("wrapping addition and subtraction stay in their lanes") {
    CHECK(same(run(EeOp::Paddw, w(1, 2, 3, 0xFFFFFFFF), w(1, 1, 1, 1)), w(2, 3, 4, 0)));
    CHECK(same(run(EeOp::Psubw, w(1, 2, 3, 0), w(1, 1, 1, 1)), w(0, 1, 2, 0xFFFFFFFF)));
    CHECK(same(run(EeOp::Paddh, h(0, 0, 0, 0, 0, 0, 0xFFFF, 1), h(0, 0, 0, 0, 0, 0, 1, 1)),
               h(0, 0, 0, 0, 0, 0, 0, 2)));
    CHECK(same(run(EeOp::Psubh, h(0, 0, 0, 0, 0, 0, 0, 1), h(0, 0, 0, 0, 0, 0, 1, 1)),
               h(0, 0, 0, 0, 0, 0, 0xFFFF, 0)));
    CHECK(run(EeOp::Paddb, q(0, 0x01FF), q(0, 0x0101)).dwords[0] == 0x0200);
    CHECK(run(EeOp::Psubb, q(0, 0x0200), q(0, 0x0101)).dwords[0] == 0x01FF);
}

TEST_CASE("signed saturation clamps at both ends") {
    CHECK(same(run(EeOp::Paddsw, w(0, 0, 0xFFFFFFFF, 0x7FFFFFFF), w(0, 0, 0x80000000, 1)),
               w(0, 0, 0x80000000, 0x7FFFFFFF)));
    CHECK(same(run(EeOp::Psubsw, w(0, 0, 0x80000000, 0x7FFFFFFF), w(0, 0, 1, 0xFFFFFFFF)),
               w(0, 0, 0x80000000, 0x7FFFFFFF)));
    CHECK(
        same(run(EeOp::Paddsh, h(0, 0, 0, 0, 0, 0, 0x8000, 0x7FFF), h(0, 0, 0, 0, 0, 0, 0xFFFF, 1)),
             h(0, 0, 0, 0, 0, 0, 0x8000, 0x7FFF)));
    CHECK(
        same(run(EeOp::Psubsh, h(0, 0, 0, 0, 0, 0, 0x8000, 0x7FFF), h(0, 0, 0, 0, 0, 0, 1, 0xFFFF)),
             h(0, 0, 0, 0, 0, 0, 0x8000, 0x7FFF)));
    CHECK(run(EeOp::Paddsb, q(0, 0x807F), q(0, 0xFF01)).dwords[0] == 0x807F);
    CHECK(run(EeOp::Psubsb, q(0, 0x807F), q(0, 0x01FF)).dwords[0] == 0x807F);
}

TEST_CASE("unsigned saturation clamps") {
    CHECK(same(run(EeOp::Padduw, w(0, 0, 0, 0xFFFFFFFF), w(0, 0, 0, 1)), w(0, 0, 0, 0xFFFFFFFF)));
    CHECK(same(run(EeOp::Psubuw, w(0, 0, 0, 1), w(0, 0, 0, 2)), w(0, 0, 0, 0)));
    CHECK(run(EeOp::Padduh, q(0, 0xFFFF), q(0, 1)).dwords[0] == 0xFFFF);
    CHECK(run(EeOp::Psubuh, q(0, 1), q(0, 2)).dwords[0] == 0);
    CHECK(run(EeOp::Paddub, q(0, 0xFF), q(0, 1)).dwords[0] == 0xFF);
    CHECK(run(EeOp::Psubub, q(0, 1), q(0, 2)).dwords[0] == 0);
}

TEST_CASE("padsbh subtracts low halves and adds high ones") {
    CHECK(same(run(EeOp::Padsbh, h(5, 5, 5, 5, 5, 5, 5, 5), h(1, 1, 1, 1, 1, 1, 1, 1)),
               h(6, 6, 6, 6, 4, 4, 4, 4)));
}

TEST_CASE("comparisons make full-lane masks") {
    CHECK(same(run(EeOp::Pcgtw, w(1, 0, 0xFFFFFFFF, 2), w(1, 1, 0, 1)), w(0, 0, 0, 0xFFFFFFFF)));
    CHECK(run(EeOp::Pcgth, q(0, 0x0002FFFF), q(0, 0x00010000)).dwords[0] == 0xFFFF0000);
    CHECK(run(EeOp::Pcgtb, q(0, 0x02FF), q(0, 0x0100)).dwords[0] == 0xFF00);
    CHECK(same(run(EeOp::Pceqw, w(1, 2, 3, 4), w(1, 0, 3, 0)), w(0xFFFFFFFF, 0, 0xFFFFFFFF, 0)));
    CHECK(run(EeOp::Pceqh, q(0, 0x00010002), q(0, 0x00010003)).dwords[0] == 0xFFFFFFFFFFFF0000);
    CHECK(run(EeOp::Pceqb, q(0, 0x0102), q(0, 0x0103)).dwords[0] == 0xFFFFFFFFFFFFFF00);
}

TEST_CASE("minimum and maximum are signed") {
    CHECK(same(run(EeOp::Pmaxw, w(0, 0, 0xFFFFFFFF, 1), w(0, 0, 0, 2)), w(0, 0, 0, 2)));
    CHECK(same(run(EeOp::Pminw, w(0, 0, 0xFFFFFFFF, 1), w(0, 0, 0, 2)), w(0, 0, 0xFFFFFFFF, 1)));
    CHECK(run(EeOp::Pmaxh, q(0, 0xFFFF), q(0, 0)).dwords[0] == 0);
    CHECK(run(EeOp::Pminh, q(0, 0xFFFF), q(0, 0)).dwords[0] == 0xFFFF);
}

TEST_CASE("absolute values saturate at the top of the range") {
    CHECK(same(run(EeOp::Pabsw, q(0, 0), w(0, 0x80000000, 0xFFFFFFFF, 3)), w(0, 0x7FFFFFFF, 1, 3)));
    CHECK(same(run(EeOp::Pabsh, q(0, 0), h(0, 0, 0, 0, 0, 0x8000, 0xFFFF, 3)),
               h(0, 0, 0, 0, 0, 0x7FFF, 1, 3)));
}

TEST_CASE("logic covers all 128 bits") {
    const u128 a = q(0xFF00FF00FF00FF00, 0xF0F0F0F0F0F0F0F0);
    const u128 b = q(0x0FF00FF00FF00FF0, 0xFF00FF00FF00FF00);

    CHECK(same(run(EeOp::Pand, a, b), q(0x0F000F000F000F00, 0xF000F000F000F000)));
    CHECK(same(run(EeOp::Por, a, b), q(0xFFF0FFF0FFF0FFF0, 0xFFF0FFF0FFF0FFF0)));
    CHECK(same(run(EeOp::Pxor, a, b), q(0xF0F0F0F0F0F0F0F0, 0x0FF00FF00FF00FF0)));
    CHECK(same(run(EeOp::Pnor, a, b), q(0x000F000F000F000F, 0x000F000F000F000F)));
}

TEST_CASE("extends interleave with rs in the high position") {
    CHECK(same(run(EeOp::Pextlw, words_a, words_b),
               w(0x22222222, 0x66666666, 0x11111111, 0x55555555)));
    CHECK(same(run(EeOp::Pextuw, words_a, words_b),
               w(0x44444444, 0x88888888, 0x33333333, 0x77777777)));
    CHECK(same(run(EeOp::Pextlh, halves_a, halves_b), h(3, 0x13, 2, 0x12, 1, 0x11, 0, 0x10)));
    CHECK(same(run(EeOp::Pextuh, halves_a, halves_b), h(7, 0x17, 6, 0x16, 5, 0x15, 4, 0x14)));

    const u128 bytes_a = q(0x0F0E0D0C0B0A0908, 0x0706050403020100);
    const u128 bytes_b = q(0x1F1E1D1C1B1A1918, 0x1716151413121110);

    CHECK(same(run(EeOp::Pextlb, bytes_a, bytes_b), q(0x0717061605150414, 0x0313021201110010)));
    CHECK(same(run(EeOp::Pextub, bytes_a, bytes_b), q(0x0F1F0E1E0D1D0C1C, 0x0B1B0A1A09190818)));
}

TEST_CASE("packs keep even lanes, with rs in the upper half") {
    CHECK(same(run(EeOp::Ppacw, words_a, words_b),
               w(0x33333333, 0x11111111, 0x77777777, 0x55555555)));
    CHECK(same(run(EeOp::Ppach, halves_a, halves_b), h(6, 4, 2, 0, 0x16, 0x14, 0x12, 0x10)));

    const u128 bytes_a = q(0x0F0E0D0C0B0A0908, 0x0706050403020100);
    const u128 bytes_b = q(0x1F1E1D1C1B1A1918, 0x1716151413121110);

    CHECK(same(run(EeOp::Ppacb, bytes_a, bytes_b), q(0x0E0C0A0806040200, 0x1E1C1A1816141210)));
}

TEST_CASE("pext5 expands 1:5:5:5 colours") {
    const u128 result = run(EeOp::Pext5, q(0, 0), w(0, 0, 0, 0x8421));

    CHECK(result.words[0] == 0x80080808);
}

TEST_CASE("ppac5 packs 8:8:8:8 colours") {
    const u128 result = run(EeOp::Ppac5, q(0, 0), w(0, 0, 0, 0x80F8F808));

    CHECK(result.words[0] == 0xFFE1);
}

TEST_CASE("pext5 and ppac5 round trip") {
    const u128 colours = w(0xFFFF, 0x7FFF, 0x8000, 0x1234);

    CHECK(same(run(EeOp::Ppac5, q(0, 0), run(EeOp::Pext5, q(0, 0), colours)), colours));
}

TEST_CASE("copies follow the manual's operand order") {
    const u128 a = q(0xAAAA, 0xBBBB);
    const u128 b = q(0xCCCC, 0xDDDD);

    CHECK(same(run(EeOp::Pcpyld, a, b), q(0xBBBB, 0xDDDD)));
    CHECK(same(run(EeOp::Pcpyud, a, b), q(0xCCCC, 0xAAAA)));
    CHECK(same(run(EeOp::Pcpyh, q(0, 0), halves_a), h(4, 4, 4, 4, 0, 0, 0, 0)));
}

TEST_CASE("shuffles rearrange rt") {
    CHECK(same(run(EeOp::Pexch, q(0, 0), halves_a), h(7, 5, 6, 4, 3, 1, 2, 0)));
    CHECK(same(run(EeOp::Pexeh, q(0, 0), halves_a), h(7, 4, 5, 6, 3, 0, 1, 2)));
    CHECK(same(run(EeOp::Prevh, q(0, 0), halves_a), h(4, 5, 6, 7, 0, 1, 2, 3)));
    CHECK(same(run(EeOp::Pexcw, q(0, 0), w(3, 2, 1, 0)), w(3, 1, 2, 0)));
    CHECK(same(run(EeOp::Pexew, q(0, 0), w(3, 2, 1, 0)), w(3, 0, 1, 2)));
    CHECK(same(run(EeOp::Prot3w, q(0, 0), w(3, 2, 1, 0)), w(3, 0, 2, 1)));
}

TEST_CASE("interleaves take the manual's lanes") {
    CHECK(same(run(EeOp::Pinth, halves_a, halves_b), h(7, 0x13, 6, 0x12, 5, 0x11, 4, 0x10)));
    CHECK(same(run(EeOp::Pinteh, halves_a, halves_b), h(6, 0x16, 4, 0x14, 2, 0x12, 0, 0x10)));
}

TEST_CASE("an operation can use its source as its destination") {
    EeState state;
    state.gpr[rs_reg] = q(0xAAAA, 0xBBBB);
    state.gpr[rt_reg] = q(0xCCCC, 0xDDDD);

    execute_ee_mmi(state, EeOp::Pcpyld, {(rs_reg << 21) | (rt_reg << 16) | (rs_reg << 11)});

    CHECK(same(state.gpr[rs_reg], q(0xBBBB, 0xDDDD)));
}

TEST_CASE("128-bit results can't change r0") {
    EeState state;
    state.gpr[rs_reg] = q(1, 1);

    execute_ee_mmi(state, EeOp::Por, {rs_reg << 21});

    CHECK(same(state.gpr[0], q(0, 0)));
}

TEST_CASE("qfsrv shifts the rs:rt pair right") {
    const u128 a = q(0xAAAAAAAAAAAAAAAA, 0x1122334455667788);
    const u128 b = q(0x99AABBCCDDEEFF00, 0xCCCCCCCCCCCCCCCC);
    EeState state;

    SECTION("no shift returns rt") {
        CHECK(same(run(EeOp::Qfsrv, a, b, state), b));
    }
    SECTION("whole doublewords") {
        state.sa = 8; // Bytes
        CHECK(same(run(EeOp::Qfsrv, a, b, state), q(0x1122334455667788, 0x99AABBCCDDEEFF00)));
    }
    SECTION("single bytes") {
        state.sa = 1;
        CHECK(same(run(EeOp::Qfsrv, a, b, state), q(0x8899AABBCCDDEEFF, 0x00CCCCCCCCCCCCCC)));
    }
}

TEST_CASE("HI and LO move as 128 bits") {
    EeState state;
    const u128 value = q(1, 2);

    run(EeOp::Pmthi, value, q(0, 0), state);
    CHECK(same(state.hi, value));
    CHECK(same(run(EeOp::Pmfhi, q(0, 0), q(0, 0), state), value));

    run(EeOp::Pmtlo, value, q(0, 0), state);
    CHECK(same(state.lo, value));
    CHECK(same(run(EeOp::Pmflo, q(0, 0), q(0, 0), state), value));
}

TEST_CASE("pmthl.lw splits rs and leaves the other words") {
    EeState state;
    state.lo = w(0xAA, 0xAA, 0xAA, 0xAA);
    state.hi = w(0xBB, 0xBB, 0xBB, 0xBB);

    run(EeOp::PmthlLw, w(4, 3, 2, 1), q(0, 0), state);

    CHECK(same(state.lo, w(0xAA, 3, 0xAA, 1)));
    CHECK(same(state.hi, w(0xBB, 4, 0xBB, 2)));
}

TEST_CASE("pmfhl formats follow the manual") {
    EeState state;
    state.lo = w(0x44444444, 0x33333333, 0x22222222, 0x11111111);
    state.hi = w(0x88888888, 0x77777777, 0x66666666, 0x55555555);

    CHECK(same(run(EeOp::PmfhlLw, q(0, 0), q(0, 0), state),
               w(0x77777777, 0x33333333, 0x55555555, 0x11111111)));
    CHECK(same(run(EeOp::PmfhlUw, q(0, 0), q(0, 0), state),
               w(0x88888888, 0x44444444, 0x66666666, 0x22222222)));
}

TEST_CASE("pmfhl.lh takes the low halfword of each word") {
    EeState state;
    state.lo = w(0x00000004, 0x00000003, 0x00000002, 0x00000001);
    state.hi = w(0x00000008, 0x00000007, 0x00000006, 0x00000005);

    CHECK(same(run(EeOp::PmfhlLh, q(0, 0), q(0, 0), state), h(8, 7, 4, 3, 6, 5, 2, 1)));
}

TEST_CASE("pmfhl.sh clamps to signed halfwords") {
    EeState state;
    state.lo = w(0, 0, 0xFFFF0000, 0x00010000);
    state.hi = w(0, 0, 0xFFFFFFFF, 0x00000005);

    CHECK(same(run(EeOp::PmfhlSh, q(0, 0), q(0, 0), state),
               h(0, 0, 0, 0, 0xFFFF, 5, 0x8000, 0x7FFF)));
}

TEST_CASE("pmfhl.slw clamps doublewords to signed words") {
    EeState state;
    state.hi = w(0, 0xFFFFFFFF, 0, 1);
    state.lo = w(0, 0, 0, 0);

    SECTION("beyond the range") {
        CHECK(
            same(run(EeOp::PmfhlSlw, q(0, 0), q(0, 0), state), q(0xFFFFFFFF80000000, 0x7FFFFFFF)));
    }
    SECTION("within the range") {
        state.hi = w(0, 0, 0, 0xFFFFFFFF);
        state.lo = w(0, 5, 0, 0xFFFFFFFE);
        CHECK(same(run(EeOp::PmfhlSlw, q(0, 0), q(0, 0), state), q(5, 0xFFFFFFFFFFFFFFFE)));
    }
}

TEST_CASE("parallel word multiplies use lanes 0 and 2") {
    EeState state;

    const u128 result = run(EeOp::Pmultw, w(9, 0xFFFFFFFE, 9, 3), w(9, 3, 9, 4), state);

    CHECK(same(result, q(0xFFFFFFFFFFFFFFFA, 12)));
    CHECK(state.lo.dwords[0] == 12);
    CHECK(state.lo.dwords[1] == 0xFFFFFFFFFFFFFFFA);
    CHECK(state.hi.dwords[1] == 0xFFFFFFFFFFFFFFFF);
}

TEST_CASE("pmultuw is unsigned") {
    CHECK(same(run(EeOp::Pmultuw, w(0, 2, 0, 0xFFFFFFFF), w(0, 3, 0, 2)), q(6, 0x1FFFFFFFE)));
}

TEST_CASE("pmaddw and pmsubw use their accumulators") {
    EeState state;
    state.lo.words[0] = 10;
    state.lo.words[2] = 20;

    SECTION("pmaddw") {
        CHECK(same(run(EeOp::Pmaddw, w(0, 3, 0, 2), w(0, 5, 0, 4), state), q(35, 18)));
    }
    SECTION("pmadduw") {
        CHECK(same(run(EeOp::Pmadduw, w(0, 3, 0, 2), w(0, 5, 0, 4), state), q(35, 18)));
    }
    SECTION("pmsubw") {
        CHECK(same(run(EeOp::Pmsubw, w(0, 3, 0, 2), w(0, 5, 0, 4), state), q(5, 2)));
    }
}

TEST_CASE("parallel divides use lanes 0 and 2") {
    EeState state;

    run(EeOp::Pdivw, w(0, 100, 0, 0xFFFFFFF9), w(0, 7, 0, 2), state);
    CHECK(state.lo.dwords[0] == 0xFFFFFFFFFFFFFFFD);
    CHECK(state.hi.dwords[0] == 0xFFFFFFFFFFFFFFFF);
    CHECK(state.lo.dwords[1] == 14);
    CHECK(state.hi.dwords[1] == 2);

    run(EeOp::Pdivuw, w(0, 100, 0, 0xFFFFFFFF), w(0, 7, 0, 2), state);
    CHECK(state.lo.dwords[0] == 0x7FFFFFFF);
    CHECK(state.hi.dwords[0] == 1);
}

TEST_CASE("pdivbw divides four words by one halfword") {
    EeState state;

    run(EeOp::Pdivbw, w(70, 0xFFFFFFF9, 9, 100), h(0xFFFF, 0, 0, 0, 0, 0, 0xFFFF, 7), state);

    CHECK(same(state.lo, w(10, 0xFFFFFFFF, 1, 14)));
    CHECK(same(state.hi, w(0, 0, 2, 2)));
}

TEST_CASE("pmulth spreads eight products across HI, LO and rd") {
    EeState state;

    const u128 result =
        run(EeOp::Pmulth, h(8, 7, 6, 5, 4, 3, 2, 0xFFFF), h(2, 2, 2, 2, 2, 2, 2, 2), state);

    CHECK(same(state.lo, w(12, 10, 4, 0xFFFFFFFE)));
    CHECK(same(state.hi, w(16, 14, 8, 6)));
    CHECK(same(result, w(14, 10, 6, 0xFFFFFFFE)));
}

TEST_CASE("pmaddh and pmsubh accumulate") {
    EeState state;
    state.lo = w(1, 1, 1, 1);
    state.hi = w(1, 1, 1, 1);

    const u128 product = h(1, 1, 1, 1, 1, 1, 1, 1);

    SECTION("pmaddh") {
        const u128 result = run(EeOp::Pmaddh, product, h(3, 3, 3, 3, 3, 3, 3, 3), state);
        CHECK(same(state.lo, w(4, 4, 4, 4)));
        CHECK(same(result, w(4, 4, 4, 4)));
    }
    SECTION("pmsubh") {
        const u128 result = run(EeOp::Pmsubh, product, h(3, 3, 3, 3, 3, 3, 3, 3), state);
        CHECK(same(state.hi, w(0xFFFFFFFE, 0xFFFFFFFE, 0xFFFFFFFE, 0xFFFFFFFE)));
        CHECK(same(result, w(0xFFFFFFFE, 0xFFFFFFFE, 0xFFFFFFFE, 0xFFFFFFFE)));
    }
}

TEST_CASE("horizontal multiplies pair adjacent halfwords") {
    EeState state;
    state.lo = w(0xAA, 0xAA, 0xAA, 0xAA);
    state.hi = w(0xBB, 0xBB, 0xBB, 0xBB);

    const u128 a = h(8, 7, 6, 5, 4, 3, 2, 1);
    const u128 b = h(1, 1, 1, 1, 1, 1, 1, 1);

    SECTION("phmadh") {
        const u128 result = run(EeOp::Phmadh, a, b, state);
        CHECK(same(result, w(15, 11, 7, 3)));
        // The word above each sum takes the product of the pair's upper halfwords, as a PS2
        // leaves it.
        CHECK(same(state.lo, w(6, 11, 2, 3)));
        CHECK(same(state.hi, w(8, 15, 4, 7)));
    }
    SECTION("phmsbh") {
        const u128 result = run(EeOp::Phmsbh, a, b, state);
        CHECK(same(result, w(1, 1, 1, 1)));
        // And that product inverted, subtracting.
        CHECK(same(state.lo, w(~6u, 1, ~2u, 1)));
        CHECK(same(state.hi, w(~8u, 1, ~4u, 1)));
    }
}
