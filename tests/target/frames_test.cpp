#include "target/frames.h"

#include <catch2/catch_test_macros.hpp>

using namespace target;

TEST_CASE("target: a frame is a header of 16 bytes and its payload, little-endian") {
    const Frame frame{Type::Ping, flag_reply, 0x11223344, {0xAA, 0xBB, 0xCC}};
    const std::vector<u8> bytes = encode(frame);
    const std::vector<u8> expected{'P',  '2',  'M',  'C',  0x02, 0x00, 0x01, 0x00, 0x44, 0x33,
                                   0x22, 0x11, 0x03, 0x00, 0x00, 0x00, 0xAA, 0xBB, 0xCC};
    CHECK(bytes == expected);
}

TEST_CASE("target: frames are read as their bytes come, however they're cut") {
    std::vector<u8> bytes = encode({Type::Hello, 0, 1, {1, 0, 0, 0}});
    const std::vector<u8> second = encode({Type::Ping, 0, 2, {}});
    bytes.insert(bytes.end(), second.begin(), second.end());

    FrameReader reader;
    std::vector<Frame> frames;
    for (const u8 byte : bytes) {
        reader.feed({&byte, 1});
        while (auto frame = reader.next()) {
            frames.push_back(std::move(*frame));
        }
    }
    REQUIRE(frames.size() == 2);
    CHECK(frames[0].type == Type::Hello);
    CHECK(frames[0].id == 1);
    CHECK(frames[0].payload == std::vector<u8>{1, 0, 0, 0});
    CHECK(frames[0].is_request());
    CHECK(frames[1].type == Type::Ping);
    CHECK(frames[1].payload.empty());
    CHECK_FALSE(reader.broken());
}

TEST_CASE("target: bytes that aren't the protocol's break the link") {
    FrameReader reader;
    const std::vector<u8> bytes(16, 0x55);
    reader.feed(bytes);
    CHECK_FALSE(reader.next());
    CHECK(reader.broken());
}

TEST_CASE("target: a payload is written and read a field at a time") {
    Writer writer;
    writer.put(u16{0x1234}).put(u32{0xCAFEF00D}).text("host:a.elf").put(u8{0}).put(u8{7});
    const std::vector<u8> bytes = writer.take();
    Reader reader{bytes};
    CHECK(reader.get<u16>() == 0x1234);
    CHECK(reader.get<u32>() == 0xCAFEF00D);
    CHECK(reader.text() == "host:a.elf");
    CHECK(reader.get<u8>() == 7);
    CHECK(reader.ok());
    CHECK(reader.get<u32>() == 0); // Past the end
    CHECK_FALSE(reader.ok());
}
