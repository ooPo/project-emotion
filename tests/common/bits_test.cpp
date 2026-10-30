#include "common/bits.h"
#include "common/types.h"

#include <catch2/catch_test_macros.hpp>

TEST_CASE("bit reads one position") {
    STATIC_CHECK(bit(u32{0x8000'0000}, 31));
    STATIC_CHECK_FALSE(bit(u32{0x8000'0000}, 30));
}

TEST_CASE("bits extracts an inclusive field") {
    // The opcode and rs fields of a MIPS instruction.
    STATIC_CHECK(bits(u32{0x8C43'0010}, 31, 26) == 0x23);
    STATIC_CHECK(bits(u32{0x8C43'0010}, 25, 21) == 2);
    STATIC_CHECK(bits(u32{0xDEAD'BEEF}, 31, 0) == 0xDEAD'BEEF);
    STATIC_CHECK(bits(u64{0xFFFF'FFFF'FFFF'FFFF}, 63, 0) == 0xFFFF'FFFF'FFFF'FFFF);
    STATIC_CHECK(bits(u8{0xF0}, 7, 4) == 0xF);
}

TEST_CASE("with_bits replaces only the field") {
    STATIC_CHECK(with_bits(u32{0xFFFF'FFFF}, 15, 8, u32{0}) == 0xFFFF'00FF);
    STATIC_CHECK(with_bits(u32{0}, 15, 8, u32{0xAB}) == 0x0000'AB00);
    STATIC_CHECK(with_bits(u32{0}, 11, 8, u32{0xFF}) == 0x0000'0F00);
    STATIC_CHECK(with_bits(u16{0xFFFF}, 7, 0, u16{0x12}) == 0xFF12);
}

TEST_CASE("sign_extend copies the top bit of the field") {
    STATIC_CHECK(sign_extend<16>(u32{0x0000'7FFF}) == 0x7FFF);
    STATIC_CHECK(sign_extend<16>(u32{0x0000'8000}) == -0x8000);
    STATIC_CHECK(sign_extend<16>(u64{0xFFFF}) == -1);
    STATIC_CHECK(sign_extend<11>(u16{0x0400}) == -0x400);
    STATIC_CHECK(sign_extend<32>(u32{0xFFFF'FFFF}) == -1);
    STATIC_CHECK(sign_extend<1>(u8{1}) == -1);
}
