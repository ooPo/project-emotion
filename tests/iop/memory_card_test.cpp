#include "iop/memory_card.h"

#include <array>
#include <catch2/catch_test_macros.hpp>
#include <vector>

namespace {

constexpr u8 card = 0x81;
constexpr u8 ack = 0x2B;
constexpr u8 terminator = 0x55;

std::vector<u8> exchange(MemoryCard& memory_card, std::vector<u8> command) {
    std::vector<u8> reply(command.size());
    memory_card.exchange(command, reply);
    return reply;
}

std::vector<u8> set_read_address(MemoryCard& memory_card, u8 page) {
    return exchange(memory_card, {card, 0x23, page, 0, 0, 0, page, 0, 0});
}

} // namespace

TEST_CASE("a card starts with no image") {
    MemoryCard memory_card;

    CHECK_FALSE(memory_card.inserted());

    memory_card.insert_blank();

    CHECK(memory_card.inserted());
    CHECK(memory_card.image().size() == 8650752);
}

TEST_CASE("simple commands end in the acknowledge and terminator") {
    MemoryCard memory_card;
    memory_card.insert_blank();

    const auto reply = exchange(memory_card, {card, 0xF3, 0, 0, 0});

    CHECK(reply[3] == ack);
    CHECK(reply[4] == terminator);
}

TEST_CASE("authentication steps that send data put the acknowledge first") {
    MemoryCard memory_card;
    memory_card.insert_blank();

    std::vector<u8> command(14);
    command[0] = card;
    command[1] = 0xF0;
    command[2] = 0x01;
    const auto reply = exchange(memory_card, command);

    CHECK(reply[3] == ack);
    CHECK(reply[12] == 0);
    CHECK(reply[13] == terminator);
}

TEST_CASE("authentication steps that take data acknowledge at the end") {
    MemoryCard memory_card;
    memory_card.insert_blank();

    std::vector<u8> command(14);
    command[0] = card;
    command[1] = 0xF0;
    command[2] = 0x06;
    const auto reply = exchange(memory_card, command);

    CHECK(reply[12] == ack);
    CHECK(reply[13] == terminator);
}

TEST_CASE("the card reports its size") {
    MemoryCard memory_card;
    memory_card.insert_blank();

    std::vector<u8> command(13);
    command[0] = card;
    command[1] = 0x26;
    const auto reply = exchange(memory_card, command);

    CHECK(reply[2] == ack);
    CHECK((reply[3] | (reply[4] << 8)) == 512);
    CHECK((reply[5] | (reply[6] << 8)) == 16);
    CHECK((reply[7] | (reply[8] << 8)) == 0x4000);
    CHECK(reply[12] == terminator);
}

TEST_CASE("the terminator can be changed and asked for") {
    MemoryCard memory_card;
    memory_card.insert_blank();

    // As a PS2's card answers them (scripts/iop-probe): setting it already ends with the new
    // one, and asking puts the acknowledge right after the command. Bytes before are 0xFF.
    CHECK(exchange(memory_card, {card, 0x27, 0x5A, 0, 0}) ==
          std::vector<u8>{0xFF, 0xFF, 0xFF, ack, 0x5A});
    CHECK(exchange(memory_card, {card, 0x28, 0, 0, 0}) ==
          std::vector<u8>{0xFF, 0xFF, ack, 0x5A, 0x5A});
}

TEST_CASE("written data reads back with its checksum") {
    MemoryCard memory_card;
    memory_card.insert_blank();

    exchange(memory_card, {card, 0x22, 3, 0, 0, 0, 3, 0, 0});
    exchange(memory_card, {card, 0x42, 2, 0x12, 0x34, 0, 0, 0});

    set_read_address(memory_card, 3);
    const auto reply = exchange(memory_card, {card, 0x43, 2, 0, 0, 0, 0, 0});

    CHECK(reply[3] == ack);
    CHECK(reply[4] == 0x12);
    CHECK(reply[5] == 0x34);
    CHECK(reply[6] == (0x12 ^ 0x34));
    CHECK(reply[7] == terminator);
}

TEST_CASE("reads carry on from where the last one stopped") {
    MemoryCard memory_card;
    memory_card.insert_blank();

    exchange(memory_card, {card, 0x22, 0, 0, 0, 0, 0, 0, 0});
    exchange(memory_card, {card, 0x42, 2, 1, 2, 0, 0, 0});

    set_read_address(memory_card, 0);
    exchange(memory_card, {card, 0x43, 1, 0, 0, 0, 0});
    const auto reply = exchange(memory_card, {card, 0x43, 1, 0, 0, 0, 0});

    CHECK(reply[4] == 2);
}

TEST_CASE("erasing sets a whole block back to ones") {
    MemoryCard memory_card;
    std::array<u8, MemoryCard::page_size> zeros{};
    memory_card.insert(zeros);

    exchange(memory_card, {card, 0x21, 0, 0, 0, 0, 0, 0, 0});
    exchange(memory_card, {card, 0x82, 0, 0});

    CHECK(memory_card.image()[0] == 0xFF);
    CHECK(memory_card.image()[511] == 0xFF);
}
