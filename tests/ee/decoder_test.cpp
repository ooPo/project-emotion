#include "ee/ee_decoder.h"

#include <catch2/catch_test_macros.hpp>
#include <set>
#include <string_view>

namespace {

struct Vector {
    u32 raw;
    std::string_view mnemonic;
};

constexpr Vector vectors[] = {
#include "decoder_vectors.inc"
};

} // namespace

TEST_CASE("the decoder agrees with the assembler") {
    for (const Vector& vector : vectors) {
        INFO(vector.mnemonic);
        CHECK(ee_op_name(decode_ee({vector.raw})) == vector.mnemonic);
    }
}

TEST_CASE("every decoded operation has an assembler vector") {
    std::set<std::string_view> seen;
    for (const Vector& vector : vectors) {
        seen.insert(vector.mnemonic);
    }

#define X(op, name)                                                                                \
    if (EeOp::op != EeOp::Unknown) {                                                               \
        INFO(name);                                                                                \
        CHECK(seen.contains(name));                                                                \
    }
    EE_OPS(X)
#undef X
}

TEST_CASE("instruction fields come from the manual's bit positions") {
    constexpr EeInstruction in{0x8C43FFFC}; // LW $3, -4($2)

    STATIC_CHECK(in.opcode() == 0x23);
    STATIC_CHECK(in.rs() == 2);
    STATIC_CHECK(in.rt() == 3);
    STATIC_CHECK(in.immediate() == 0xFFFC);
    STATIC_CHECK(in.signed_immediate() == -4);
}

TEST_CASE("unassigned encodings are unknown") {
    CHECK(decode_ee({0xEC000000}) == EeOp::Unknown); // Opcode 0x3B
    CHECK(decode_ee({0x00000001}) == EeOp::Unknown); // SPECIAL funct 1
    CHECK(decode_ee({0x70000000}) == EeOp::Unknown); // MMI group not implemented yet
}
