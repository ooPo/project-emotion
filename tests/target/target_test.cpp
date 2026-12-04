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
