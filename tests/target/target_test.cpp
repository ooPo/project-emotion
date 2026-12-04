#include "target/target.h"

#include "ee/ee_exceptions.h"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <string>
#include <vector>

using namespace target;

namespace {

// A link that keeps what the target sends.
struct Kept : Link {
    void send(const Frame& frame) override { frames.push_back(frame); }
    // The host's files: one, by name, read whole in one go and then at its end.
    std::optional<Frame> ask(Type type, std::vector<u8> payload) override {
        const Frame request{type, 0, ++asked, std::move(payload)};
        Reader reader{request.payload};
        switch (type) {
        case Type::FileOpen:
            reader.get<u32>();
            if (reader.text() != file_name) {
                return reply_to(request, Status::NotFound);
            }
            at_end = false;
            return reply_to(request, Status::Ok, Writer{}.put(s32{5}).take());
        case Type::FileRead:
            return reply_to(request, Status::Ok,
                            std::exchange(at_end, true) ? std::vector<u8>{} : file);
        default: return reply_to(request, Status::Ok);
        }
    }
    std::vector<Frame> frames;
    std::string file_name;
    std::vector<u8> file;
    bool at_end = false;
    u32 asked = 0;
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

    // A BIOS that goes round in one place, so that the machine can run and nothing happens.
    static constexpr std::array<u8, 8> spin{0x00, 0x00, 0xF0, 0x0B, 0, 0, 0, 0}; // j 0xBFC00000
    Target target{[] { return make_ps2(spin); }, "playable"};

    // Starts a program, as far as a machine with no kernel goes: the target takes it as running.
    void start() {
        link.file_name = "host:demo.elf";
        link.file = {0x7F, 'E', 'L', 'F'};
        const Frame reply =
            ask(Type::Run,
                Writer{}.put(u8{0}).put(u8{0}).put(u16{1}).text("host:demo.elf").put(u8{0}).take());
        Reader reader{reply.payload};
        REQUIRE(static_cast<Status>(reader.get<s32>()) == Status::Ok);
        link.frames.clear();
    }
    // An exception taken by the EE, with these in $v1 and $a0.
    void raise(EeException exception, u32 v1 = 0, u32 a0 = 0) {
        EeState& state = target.ps2().ee.state();
        state.gpr[3].words[0] = v1;
        state.gpr[4].words[0] = a0;
        take_ee_exception(state, exception, 0x00100000, false);
        state.cop0[cop0::status] &= ~cop0::status_exl; // As if its handler had returned
        state.jump_to(0xBFC00000);
    }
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

TEST_CASE("target: RUN wants a program of the host's that's an ELF, for the EE") {
    Host host;
    const auto run = [&host](u8 processor, std::string_view path) {
        return status_of(
            host.ask(Type::Run,
                     Writer{}.put(processor).put(u8{0}).put(u16{1}).text(path).put(u8{0}).take()));
    };
    host.link.file_name = "host:notes.txt";
    host.link.file = {'h', 'e', 'l', 'l', 'o'};
    CHECK(run(0, "host:missing.elf") == Status::NotFound);
    CHECK(run(0, "host:notes.txt") == Status::BadRequest);
    CHECK(run(0, "cdrom0:\\\\SLUS_000.00;1") == Status::NotFound);
    CHECK(run(1, "host:module.irx") == Status::Unsupported);
    CHECK(status_of(host.ask(Type::Run, Writer{}.put(u32{0}).take())) == Status::BadRequest);
    CHECK_FALSE(host.target.running());
}

TEST_CASE("target: STOP with nothing running is answered and does nothing") {
    Host host;
    CHECK(status_of(host.ask(Type::Stop)) == Status::Ok);
    CHECK_FALSE(host.target.running());
}

TEST_CASE("target: a program that calls the kernel's Exit ends with an EXIT event") {
    Host host;
    host.start();
    CHECK(host.target.running());
    CHECK(
        status_of(host.ask(
            Type::Run,
            Writer{}.put(u8{0}).put(u8{0}).put(u16{1}).text("host:demo.elf").put(u8{0}).take())) ==
        Status::Busy);
    host.link.frames.clear();
    host.target.run_slice();
    CHECK(host.link.frames.empty());

    host.raise(EeException::Syscall, 4, static_cast<u32>(-3));
    host.target.run_slice();
    REQUIRE(host.link.frames.size() == 1);
    CHECK(host.link.frames[0].type == Type::Exit);
    CHECK(host.link.frames[0].flags == flag_event);
    CHECK(host.link.frames[0].payload == std::vector<u8>{0xFD, 0xFF, 0xFF, 0xFF});
    CHECK_FALSE(host.target.running());
    // And another can be run, from a new machine.
    host.start();
    CHECK(host.target.running());
}

TEST_CASE("target: an exception the program hasn't taken for itself ends it") {
    Host host;
    host.start();
    SECTION("with a record of it") {
        host.target.ps2().ee.state().gpr[5].words[0] = 0x12345678;
        host.raise(EeException::AddressErrorLoad);
        host.target.run_slice();
        REQUIRE(host.link.frames.size() == 1);
        CHECK(host.link.frames[0].type == Type::Exception);
        Reader reader{host.link.frames[0].payload};
        CHECK(reader.get<u32>() == 0); // The EE
        CHECK(((reader.get<u32>() >> 2) & 31) == 4);
        CHECK(reader.get<u32>() == 0x00100000); // EPC
        reader.get<u32>();
        reader.get<u32>();
        for (int i = 0; i < 5; ++i) {
            reader.get<u128>();
        }
        CHECK(reader.get<u128>().words[0] == 0x12345678);
        CHECK(reader.rest().size() == 26 * 16);
        CHECK_FALSE(host.target.running());
    }
    SECTION("but not one it asked the kernel to send it") {
        host.raise(EeException::Syscall, 14, 4); // SetVCommonHandler(4, ...)
        host.raise(EeException::AddressErrorLoad);
        host.raise(EeException::Syscall, 13, 2); // SetVTLBRefillHandler(2, ...)
        host.raise(EeException::TlbRefillLoad);
        host.target.run_slice();
        CHECK(host.link.frames.empty());
        CHECK(host.target.running());
        // The refill handler isn't the common one's.
        host.raise(EeException::TlbInvalidLoad);
        host.target.run_slice();
        REQUIRE(host.link.frames.size() == 1);
        CHECK(host.link.frames[0].type == Type::Exception);
    }
}

TEST_CASE("target: what the consoles print is sent after the slice it was printed in") {
    Host host;
    host.start();
    host.target.tty(0, "from the EE");
    host.target.tty(1, "from the IOP");
    host.target.tty(0, "and again");
    host.target.run_slice();
    REQUIRE(host.link.frames.size() == 2);
    CHECK(host.link.frames[0].type == Type::Tty);
    const std::string_view ee = "from the EE\nand again\n";
    std::vector<u8> expected{0, 0, 0, 0};
    expected.insert(expected.end(), ee.begin(), ee.end());
    CHECK(host.link.frames[0].payload == expected);
    CHECK(host.link.frames[1].payload[0] == 1);
}

TEST_CASE("target: STOP ends a program with no event, and the machine is new") {
    Host host;
    host.start();
    host.target.ps2().bus.write<u32>(0x00100000, 0xCAFEF00D);
    CHECK(status_of(host.ask(Type::Stop)) == Status::Ok);
    CHECK_FALSE(host.target.running());
    CHECK(host.target.ps2().bus.read<u32>(0x00100000) == 0);
    host.target.run_slice();
    CHECK(host.link.frames.size() == 1); // Only STOP's reply
}

TEST_CASE("target: a program nobody asks after is left standing until somebody does") {
    Host host;
    host.start();
    host.target.park_after = Tick{2} * 2'949'120 * ticks_per_ee_cycle;
    host.target.run_slice();
    CHECK(host.target.running());
    host.target.run_slice();
    CHECK_FALSE(host.target.running());
    host.ask(Type::Ping);
    CHECK(host.target.running());
}
