#include "target/target.h"

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <vector>

using namespace target;

namespace {

// A link that keeps what the target sends.
struct Kept : Link {
    void send(const Frame& frame) override { frames.push_back(frame); }
    std::vector<Frame> frames;
};

// A target on a machine with no BIOS, and the host's side of a link to it.
struct Host {
    Host() { target.attach(&link); }

    // Makes a request and gives its reply, which must be the only frame sent for it.
    Frame ask(Type type, std::vector<u8> payload = {}) {
        link.frames.clear();
        target.receive({type, 0, ++id, std::move(payload)});
        REQUIRE(link.frames.size() == 1);
        REQUIRE(link.frames[0].flags == flag_reply);
        REQUIRE(link.frames[0].id == id);
        REQUIRE(link.frames[0].type == type);
        return link.frames[0];
    }

    Target target{[] { return make_ps2(); }, "playable"};
    Kept link;
    u32 id = 0;
};

std::vector<u8> memory_request(u8 space, u8 width, u32 address, u32 count,
                               std::vector<u8> data = {}) {
    Writer writer;
    writer.put(space).put(width).put(u16{0}).put(address).put(count);
    writer.put(std::span<const u8>{data});
    return writer.take();
}

std::vector<u8> body_of(const Frame& reply) {
    return {reply.payload.begin() + 4, reply.payload.end()};
}

Status status_of(const Frame& reply) {
    Reader reader{reply.payload};
    return static_cast<Status>(reader.get<s32>());
}

} // namespace

TEST_CASE("target: HELLO says it's an emulator, what it can do and what it is") {
    Host host;
    const Frame reply = host.ask(Type::Hello, Writer{}.put(u16{1}).put(u16{0}).take());
    Reader reader{reply.payload};
    CHECK(static_cast<Status>(reader.get<s32>()) == Status::Ok);
    CHECK(reader.get<u16>() == 1);
    CHECK(reader.get<u16>() == 0);
    CHECK(reader.get<u32>() == kind_emulator);
    const u64 capabilities = reader.get<u64>();
    CHECK((capabilities & capability::deterministic) != 0);
    CHECK((capabilities & capability::run_iop) == 0);
    const auto rest = reader.rest();
    const std::string identity{rest.begin(), rest.end()};
    CHECK(identity.contains("stub=Project Emotion\n"));
    CHECK(identity.contains("machine=playable\n"));
    CHECK(identity.contains("deterministic=from_idle_or_held\n"));
    CHECK(identity.contains("ee_prid=0x2e20\n"));
    CHECK(identity.contains("ee_ram=33554432\n"));
}

TEST_CASE("target: HELLO from a later major version is refused") {
    Host host;
    CHECK(status_of(host.ask(Type::Hello, Writer{}.put(u16{2}).put(u16{0}).take())) ==
          Status::BadRequest);
}

TEST_CASE("target: PING gives back what it was sent") {
    Host host;
    const Frame reply = host.ask(Type::Ping, {1, 2, 3});
    CHECK(reply.payload == std::vector<u8>{0, 0, 0, 0, 1, 2, 3});
}

TEST_CASE("target: RESET is answered, and then the link closes") {
    Host host;
    CHECK(status_of(host.ask(Type::Reset, Writer{}.put(u32{0}).take())) == Status::Ok);
    CHECK(host.target.closing());
    host.ask(Type::Ping);
    CHECK_FALSE(host.target.closing());
}

TEST_CASE("target: a request it has no answer for is unsupported, and a reply is ignored") {
    Host host;
    CHECK(status_of(host.ask(Type::Debug)) == Status::Unsupported);
    host.link.frames.clear();
    host.target.receive({Type::FileOpen, flag_reply, 1, {}});
    CHECK(host.link.frames.empty());
}

TEST_CASE("target: the BIOS's version is read from the ROM's directory") {
    // Two files, RESET of 0x20 bytes holding the directory itself and ROMVER after it.
    std::vector<u8> rom(0x100, 0);
    const auto entry = [&rom](std::size_t at, std::string_view name, u32 size) {
        std::copy(name.begin(), name.end(), rom.begin() + static_cast<std::ptrdiff_t>(at));
        std::memcpy(rom.data() + at + 12, &size, sizeof(size));
    };
    entry(0x00, "RESET", 0x30);
    entry(0x10, "ROMVER", 15);
    const std::string_view version = "0160AC20020207\n";
    std::copy(version.begin(), version.end(), rom.begin() + 0x30);
    CHECK(rom_version(rom) == "0160AC20020207");
    CHECK(rom_version(std::vector<u8>(0x40, 0)).empty());
}

TEST_CASE("target: memory is written and read, as a block and by width") {
    Host host;
    const std::vector<u8> bytes{1, 2, 3, 4, 5, 6, 7, 8};
    CHECK(status_of(host.ask(Type::Write, memory_request(space_ee, 0, 0x80100000, 8, bytes))) ==
          Status::Ok);
    // kseg1 is the same memory, and so is a width of 4.
    const Frame block = host.ask(Type::Read, memory_request(space_ee, 0, 0xA0100000, 8));
    CHECK(status_of(block) == Status::Ok);
    CHECK(body_of(block) == bytes);
    CHECK(body_of(host.ask(Type::Read, memory_request(space_ee, 4, 0x80100004, 1))) ==
          std::vector<u8>{5, 6, 7, 8});
    CHECK(host.target.ps2().bus.read<u32>(0x00100000) == 0x04030201);
}

TEST_CASE("target: a hardware register takes accesses of the width asked") {
    Host host;
    constexpr u32 t0_count = 0x10000000;
    CHECK(status_of(host.ask(Type::Write, memory_request(space_ee, 4, 0xB0000000, 1,
                                                         {0x34, 0x12, 0, 0}))) == Status::Ok);
    CHECK(host.target.ps2().bus.read<u32>(t0_count) == 0x1234);
    CHECK(body_of(host.ask(Type::Read, memory_request(space_ee, 4, 0xB0000000, 1))) ==
          std::vector<u8>{0x34, 0x12, 0, 0});
    // A block isn't for devices.
    CHECK(status_of(host.ask(Type::Read, memory_request(space_ee, 0, 0xB0000000, 4))) ==
          Status::BadAddress);
}

TEST_CASE("target: the IOP's memory is reached in its own space") {
    Host host;
    CHECK(status_of(host.ask(Type::Write, memory_request(space_iop, 4, 0x80010000, 1,
                                                         {0xEF, 0xBE, 0xAD, 0xDE}))) == Status::Ok);
    CHECK(host.target.ps2().iop_bus.read<u32>(0x00010000) == 0xDEADBEEF);
    CHECK(body_of(host.ask(Type::Read, memory_request(space_iop, 1, 0x00010003, 1))) ==
          std::vector<u8>{0xDE});
    CHECK(status_of(host.ask(Type::Read, memory_request(space_iop, 16, 0x00010000, 1))) ==
          Status::BadRequest);
}

TEST_CASE("target: an address with nothing at it, or misaligned, is a bad address") {
    Host host;
    CHECK(status_of(host.ask(Type::Read, memory_request(space_ee, 4, 0xA8000000, 1))) ==
          Status::BadAddress);
    CHECK(status_of(host.ask(Type::Read, memory_request(space_ee, 4, 0x80100002, 1))) ==
          Status::BadAddress);
    // kuseg with nothing in the TLB.
    CHECK(status_of(host.ask(Type::Read, memory_request(space_ee, 4, 0x00100000, 1))) ==
          Status::BadAddress);
    // The ROM isn't written.
    CHECK(status_of(host.ask(Type::Write, memory_request(space_ee, 0, 0xBFC00000, 1, {0}))) ==
          Status::BadAddress);
    // And a write wants as much data as it says.
    CHECK(status_of(host.ask(Type::Write, memory_request(space_ee, 4, 0x80100000, 2, {0}))) ==
          Status::BadRequest);
}
