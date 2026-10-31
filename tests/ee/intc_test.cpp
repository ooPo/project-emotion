#include "ee/ee_intc.h"

#include <catch2/catch_test_macros.hpp>
#include <optional>

namespace {

u128 word(u32 value) {
    u128 result{};
    result.words[0] = value;
    return result;
}

u32 read_word(EeIntc& intc, u32 address) {
    return intc.read(address, 4).words[0];
}

} // namespace

TEST_CASE("requests latch in I_STAT") {
    EeIntc intc;

    intc.raise(EeIntc::timer0);

    CHECK(read_word(intc, EeIntc::stat_address) == 1u << 9);
}

TEST_CASE("writing 1 clears I_STAT bits") {
    EeIntc intc;
    intc.raise(2);
    intc.raise(3);

    intc.write(EeIntc::stat_address, 4, word(1u << 2));

    CHECK(read_word(intc, EeIntc::stat_address) == 1u << 3);
}

TEST_CASE("writing 1 toggles I_MASK bits") {
    EeIntc intc;

    intc.write(EeIntc::mask_address, 4, word(0b101));
    CHECK(read_word(intc, EeIntc::mask_address) == 0b101);

    intc.write(EeIntc::mask_address, 4, word(0b110));
    CHECK(read_word(intc, EeIntc::mask_address) == 0b011);
}

TEST_CASE("only the 15 defined bits exist") {
    EeIntc intc;

    intc.write(EeIntc::mask_address, 4, word(0xFFFFFFFF));

    CHECK(read_word(intc, EeIntc::mask_address) == 0x7FFF);
}

TEST_CASE("INT0 follows unmasked requests") {
    EeIntc intc;
    std::optional<bool> level;
    intc.on_int0 = [&](bool asserted) { level = asserted; };

    intc.raise(4);
    CHECK(level == false);

    intc.write(EeIntc::mask_address, 4, word(1u << 4));
    CHECK(level == true);

    intc.write(EeIntc::stat_address, 4, word(1u << 4));
    CHECK(level == false);
}

TEST_CASE("masking a pending request drops INT0") {
    EeIntc intc;
    std::optional<bool> level;
    intc.on_int0 = [&](bool asserted) { level = asserted; };

    intc.write(EeIntc::mask_address, 4, word(1u << 4));
    intc.raise(4);
    CHECK(level == true);

    intc.write(EeIntc::mask_address, 4, word(1u << 4));
    CHECK(level == false);
}
