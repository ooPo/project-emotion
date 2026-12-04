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

// A sequence's steps, written as its payload.
struct Steps {
    explicit Steps(u8 flags = 0, u32 limit = 4096) {
        bytes.put(u8{0}).put(flags).put(u16{0}).put(limit);
    }
    Steps& step(u8 op, u8 width, u32 operand) {
        bytes.put(op).put(width).put(u16{0}).put(operand);
        return *this;
    }
    Steps& read(u8 width, u32 address) { return step(1, width, address); }
    Steps& write(u8 width, u32 address, u64 value, u64 high = 0) {
        step(2, width, address);
        bytes.put(static_cast<u32>(value));
        if (width > 4) {
            bytes.put(static_cast<u32>(value >> 32));
        }
        if (width > 8) {
            bytes.put(high);
        }
        return *this;
    }
    Steps& delay(u32 cycles) { return step(3, 0, cycles); }
    Steps& time() { return step(4, 0, 0); }
    Steps& wait(u8 width, u32 address, u32 timeout, u32 mask, u32 value) {
        step(5, width, address);
        bytes.put(timeout).put(mask).put(value);
        return *this;
    }
    Steps& repeat(u32 times) { return step(6, 0, times); }
    Steps& end() { return step(7, 0, 0); }
    Steps& call(u32 address) { return step(8, 4, address); }
    Writer bytes;
};

// What a sequence's reply says: its status, the steps done and the results.
struct Measured {
    explicit Measured(const Frame& reply) {
        Reader reader{reply.payload};
        status = static_cast<Status>(reader.get<s32>());
        steps = reader.get<u32>();
        const u32 size = reader.get<u32>();
        const auto rest = reader.rest();
        results.assign(rest.begin(), rest.end());
        REQUIRE((status == Status::Ok || status == Status::Timeout || status == Status::Fault
                     ? results.size() == size
                     : results.empty()));
    }
    u32 word(std::size_t at) const {
        u32 value = 0;
        std::memcpy(&value, results.data() + at, sizeof(value));
        return value;
    }
    Status status;
    u32 steps = 0;
    std::vector<u8> results;
};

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
    constexpr u64 all = capability::memory_ee | capability::memory_iop | capability::run_ee |
                        capability::sequence | capability::call | capability::screenshot |
                        capability::live | capability::host_files | capability::reset |
                        capability::display | capability::pad | capability::debug;
    CHECK((capabilities & all) == all);
    CHECK((capabilities &
           (capability::run_iop | capability::sequence_iop | capability::savestate)) == 0);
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
    // A type the protocol hasn't, as one to come would be.
    CHECK(status_of(host.ask(static_cast<Type>(0x0901))) == Status::Unsupported);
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

constexpr u32 ram = 0x80100000;

TEST_CASE("target: a sequence's writes and reads are made by the EE, each of its width") {
    Host host;
    host.target.ps2().ee.state().gpr[5].dwords[0] = 0x1122334455667788;
    const u32 pc = host.target.ps2().ee.state().pc;
    Steps steps;
    steps.write(4, ram, 0x11223344).read(4, ram).read(2, ram + 2).read(1, ram + 1);
    steps.write(8, ram + 8, 0x0102030405060708).read(8, ram + 8);
    steps.write(16, ram + 16, 0xA1A2A3A4A5A6A7A8, 0xB1B2B3B4B5B6B7B8).read(16, ram + 16);
    const Measured measured{host.ask(Type::Sequence, steps.bytes.take())};
    CHECK(measured.status == Status::Ok);
    CHECK(measured.steps == 8);
    const std::vector<u8> expected{0x44, 0x33, 0x22, 0x11, 0x22, 0x11, 0x33, 0x08, 0x07, 0x06, 0x05,
                                   0x04, 0x03, 0x02, 0x01, 0xA8, 0xA7, 0xA6, 0xA5, 0xA4, 0xA3, 0xA2,
                                   0xA1, 0xB8, 0xB7, 0xB6, 0xB5, 0xB4, 0xB3, 0xB2, 0xB1};
    CHECK(measured.results == expected);
    // And the EE is where it was, with what it had.
    CHECK(host.target.ps2().ee.state().gpr[5].dwords[0] == 0x1122334455667788);
    CHECK((host.target.ps2().ee.state().pc & 0xFFFFFFF8) == (pc & 0xFFFFFFF8));
}

TEST_CASE("target: a sequence's times are the EE's Count, a few cycles apart") {
    Host host;
    Steps steps;
    steps.time().time().delay(1000).time();
    const Measured measured{host.ask(Type::Sequence, steps.bytes.take())};
    CHECK(measured.status == Status::Ok);
    REQUIRE(measured.results.size() == 12);
    const u32 pair = measured.word(4) - measured.word(0);
    CHECK(pair > 0);
    CHECK(pair < 32);
    CHECK(measured.word(8) - measured.word(4) >= 1000);
    CHECK(measured.word(8) - measured.word(4) < 1100);

    // And the same again from the same machine gives the same cycles between them.
    Host other;
    Steps again;
    again.time().time().delay(1000).time();
    const Measured second{other.ask(Type::Sequence, again.bytes.take())};
    CHECK(second.results == measured.results);
}

TEST_CASE("target: a repeat's steps and results are counted each time round") {
    Host host;
    Steps steps;
    steps.write(4, ram, 7).repeat(3).read(4, ram).repeat(2).time().end().end();
    const Measured measured{host.ask(Type::Sequence, steps.bytes.take())};
    CHECK(measured.status == Status::Ok);
    // The write, the repeat, and three times round: a read, a repeat, two times and two ends,
    // and an end.
    CHECK(measured.steps == 2 + 3 * (1 + 1 + 2 * 2 + 1));
    CHECK(measured.results.size() == 3 * (4 + 2 * 4));
    CHECK(measured.word(0) == 7);
    CHECK(measured.word(12) == 7);
}

TEST_CASE("target: a wait ends when what it reads is what it wants, or with its timeout") {
    Host host;
    SECTION("met") {
        Steps steps;
        steps.write(4, ram, 0xABCD1234).wait(2, ram, 100000, 0x0FF0, 0x0230);
        const Measured measured{host.ask(Type::Sequence, steps.bytes.take())};
        CHECK(measured.status == Status::Ok);
        CHECK(measured.steps == 2);
        REQUIRE(measured.results.size() == 4);
        CHECK(measured.word(0) < 32);
    }
    SECTION("not met") {
        Steps steps;
        steps.write(4, ram, 1).read(4, ram).wait(4, ram, 5000, 0xFFFFFFFF, 2).read(4, ram);
        const Measured measured{host.ask(Type::Sequence, steps.bytes.take())};
        CHECK(measured.status == Status::Timeout);
        CHECK(measured.steps == 2);
        CHECK(measured.results == std::vector<u8>{1, 0, 0, 0});
    }
}

TEST_CASE("target: a step that raises an exception ends the sequence with what came before") {
    Host host;
    Steps steps;
    steps.write(4, ram, 9).read(4, ram).read(4, 0x00000040).read(4, ram);
    const Measured measured{host.ask(Type::Sequence, steps.bytes.take())};
    CHECK(measured.status == Status::Fault);
    CHECK(measured.steps == 2);
    CHECK(measured.results == std::vector<u8>{9, 0, 0, 0});
    // The target is still good for another.
    Steps more;
    more.read(4, ram);
    CHECK(Measured{host.ask(Type::Sequence, more.bytes.take())}.status == Status::Ok);
}

TEST_CASE("target: a sequence calls code the host has written, and keeps what it returns") {
    Host host;
    // jr $ra, with ori $v0, $zero, 0x1234 in its delay slot.
    CHECK(status_of(host.ask(Type::Write, memory_request(space_ee, 4, ram, 2,
                                                         {0x08, 0x00, 0xE0, 0x03, 0x34, 0x12, 0x02,
                                                          0x34}))) == Status::Ok);
    Steps steps;
    steps.call(ram).time();
    const Measured measured{host.ask(Type::Sequence, steps.bytes.take())};
    CHECK(measured.status == Status::Ok);
    CHECK(measured.steps == 2);
    REQUIRE(measured.results.size() == 8);
    CHECK(measured.word(0) == 0x1234);
}

TEST_CASE("target: a sequence that can't be run is refused before anything is done") {
    Host host;
    const auto refused = [&host](Steps& steps) {
        return status_of(host.ask(Type::Sequence, steps.bytes.take()));
    };
    Steps misaligned;
    misaligned.read(4, ram + 2);
    CHECK(refused(misaligned) == Status::BadAddress);
    Steps unended;
    unended.repeat(2).time();
    CHECK(refused(unended) == Status::BadRequest);
    Steps too_deep;
    too_deep.repeat(2).repeat(2).repeat(2).repeat(2).end().end().end().end();
    CHECK(refused(too_deep) == Status::BadRequest);
    Steps over_limit{0, 8};
    over_limit.repeat(3).time().end();
    CHECK(refused(over_limit) == Status::BadRequest);
    Steps a_width;
    a_width.read(3, ram);
    CHECK(refused(a_width) == Status::BadRequest);
    Writer for_the_iop;
    for_the_iop.put(u8{1}).put(u8{0}).put(u16{0}).put(u32{64});
    CHECK(status_of(host.ask(Type::Sequence, for_the_iop.take())) == Status::Unsupported);
}

TEST_CASE("target: DISPLAY gives the GS's privileged registers as written, and which were") {
    Host host;
    Ps2& ps2 = host.target.ps2();
    ps2.bus.write<u64>(0x12000000, 0x0000000000008001); // PMODE
    ps2.bus.write<u64>(0x12000070, 0x0000000000001400); // DISPFB1
    ps2.bus.write<u64>(0x12000070, 0x0000000000001480);
    const Frame reply = host.ask(Type::Display);
    Reader reader{reply.payload};
    CHECK(static_cast<Status>(reader.get<s32>()) == Status::Ok);
    CHECK(reader.get<u32>() == ((1u << 0) | (1u << 7)));
    CHECK(reader.get<u32>() == 3);
    CHECK(reader.get<u64>() == 0x8001);
    for (int i = 1; i < 7; ++i) {
        reader.get<u64>();
    }
    CHECK(reader.get<u64>() == 0x1480);
    CHECK(reader.rest().size() == 8 * 8);
}

TEST_CASE("target: SCREENSHOT reads a rectangle of the GS's memory in the format asked") {
    Host host;
    Vram& vram = host.target.ps2().gs.vram();
    vram.write_pixel(Psm::Ct32, 0x40, 640, 2, 1, 0x80332211);
    vram.write_pixel(Psm::Ct32, 0x40, 640, 3, 1, 0x80665544);
    const auto rectangle = [](u16 format) {
        return Writer{}
            .put(u32{0})
            .put(u32{0x40})
            .put(u16{10})
            .put(format)
            .put(u16{2})
            .put(u16{1})
            .put(u16{2})
            .put(u16{1})
            .take();
    };
    const Frame whole = host.ask(Type::Screenshot, rectangle(0x00));
    CHECK(body_of(whole) == std::vector<u8>{2, 0, 1, 0, 0x00, 0x01, 0, 0, 0x11, 0x22, 0x33, 0x80,
                                            0x44, 0x55, 0x66, 0x80});
    const Frame three = host.ask(Type::Screenshot, rectangle(0x01));
    CHECK(body_of(three) ==
          std::vector<u8>{2, 0, 1, 0, 0x01, 0x01, 0, 0, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66});
    CHECK(status_of(host.ask(Type::Screenshot, rectangle(0x13))) == Status::BadRequest);
    // And with no rectangle, the frame being shown: none yet on a machine that hasn't run.
    const Frame shown = host.ask(Type::Screenshot, Writer{}.put(u32{0}).take());
    CHECK(status_of(shown) == Status::Ok);
    CHECK(body_of(shown).size() >= 8);
}

TEST_CASE("target: PAD presses the first port's controller, and it stays pressed") {
    Host host;
    const auto pad = [](u8 port, u8 plugged, u16 buttons) {
        return Writer{}
            .put(port)
            .put(plugged)
            .put(buttons)
            .put(u8{0x10})
            .put(u8{0x20})
            .put(u8{0x30})
            .put(u8{0x40})
            .take();
    };
    const auto poll = [&host] {
        // A read of what's pressed, as a program makes one through the SIO2: the two bytes of
        // buttons, low when down.
        Ps2& ps2 = host.target.ps2();
        constexpr u32 sio2 = 0x1F808200;
        ps2.iop_bus.write<u32>(sio2 + 0x00, 5u << 8 | 5u << 18); // One command of five bytes
        for (const u8 byte : std::array<u8, 5>{0x01, 0x42, 0x00, 0x00, 0x00}) {
            ps2.iop_bus.write<u8>(sio2 + 0x60, byte);
        }
        ps2.iop_bus.write<u32>(sio2 + 0x68, 0x01); // Start
        ps2.machine.run_until(ps2.machine.latest_time() + 10'000 * ticks_per_ee_cycle);
        // Five bytes come back, the buttons in the last two.
        u32 buttons = 0;
        for (unsigned n = 0; n < 5; ++n) {
            const u8 byte = ps2.iop_bus.read<u8>(sio2 + 0x64);
            if (n >= 3) {
                buttons |= static_cast<u32>(byte) << (8 * (n - 3));
            }
        }
        return static_cast<u16>(~buttons);
    };
    constexpr u16 cross_and_start = (1u << 14) | (1u << 3);
    const Frame reply = host.ask(Type::Pad, pad(0, 1, cross_and_start));
    CHECK(body_of(reply) == std::vector<u8>{1, 0, 0, 0, 0, 0, 0, 0});
    CHECK(poll() == cross_and_start);
    // Through a new machine, too.
    host.start();
    CHECK(status_of(host.ask(Type::Stop)) == Status::Ok);
    CHECK(poll() == cross_and_start);
    // The polls are counted, and a controller taken out has nothing pressed.
    const Frame out = host.ask(Type::Pad, pad(0, 0, cross_and_start));
    CHECK(body_of(out) == std::vector<u8>{1, 0, 0, 0, 1, 0, 0, 0});
    CHECK(poll() == 0);
    CHECK(status_of(host.ask(Type::Pad, pad(1, 1, 0))) == Status::Unsupported);
}

namespace {

// A DEBUG request, and its reply taken apart.
struct Debugged {
    Status status;
    u32 held = 0, holds = 0, flags = 0, running = 0;
    std::vector<u8> frame;

    u64 reg(u32 number) const {
        u64 value = 0;
        std::memcpy(&value, frame.data() + number * 16, sizeof(value));
        return value;
    }
    u32 word(u32 index) const { // 0 Status, 1 Cause, 2 EPC, 3 BadVAddr
        u32 value = 0;
        std::memcpy(&value, frame.data() + 32 * 16 + index * 4, sizeof(value));
        return value;
    }
};

Debugged debug(Host& host, u32 what, u32 argument = 0, std::span<const u8> data = {}) {
    const Frame reply = host.ask(Type::Debug, Writer{}.put(what).put(argument).put(data).take());
    Reader reader{reply.payload};
    Debugged result{static_cast<Status>(reader.get<s32>()), 0, 0, 0, 0, {}};
    if (result.status == Status::Ok) {
        result.held = reader.get<u32>();
        result.holds = reader.get<u32>();
        result.flags = reader.get<u32>();
        result.running = reader.get<u32>();
        const auto rest = reader.rest();
        result.frame.assign(rest.begin(), rest.end());
    }
    return result;
}

constexpr u32 debug_state = 0, debug_flags = 1, debug_registers = 2, debug_continue = 3,
              debug_step = 4, debug_halt = 5, debug_watch = 6, debug_extra = 7, debug_vu0 = 9;

} // namespace

TEST_CASE("target: with the hold flag an exception holds the program where it would go on") {
    Host host;
    host.start();
    CHECK(debug(host, debug_flags, 1).flags == 1);
    EeState& state = host.target.ps2().ee.state();
    state.gpr[4].dwords[0] = 0x1234;
    state.cop0[cop0::status] = 2u << 3 | cop0::status_ie;
    take_ee_exception(state, EeException::Break, 0x00100040, false);
    CHECK(!host.target.running()); // Time stands still under a hold
    host.link.frames.clear();
    host.target.run_slice();
    REQUIRE(host.link.frames.size() == 1);
    CHECK(host.link.frames[0].type == Type::Held);
    CHECK(host.link.frames[0].flags == flag_event);

    Debugged held = debug(host, debug_state);
    CHECK(held.held == 1);
    CHECK(held.holds == 1);
    CHECK((held.running & 1) == 1);
    REQUIRE(held.frame.size() == 32 * 16 + 4 * 4 + 2 * 8);
    CHECK(held.reg(4) == 0x1234);
    CHECK((held.word(1) >> 2 & 31) == 9);
    CHECK(held.word(2) == 0x00100040);
    CHECK((held.word(0) & cop0::status_exl) != 0);

    // Its registers are the host's to change, the place it goes on from among them.
    std::vector<u8> frame = held.frame;
    const u64 changed = 0x5678;
    std::memcpy(frame.data() + 4 * 16, &changed, sizeof(changed));
    const u32 onward = 0x00100044;
    std::memcpy(frame.data() + 32 * 16 + 8, &onward, sizeof(onward));
    CHECK(debug(host, debug_registers, 0, frame).reg(4) == 0x5678);
    const Debugged gone = debug(host, debug_continue);
    CHECK(gone.held == 0);
    CHECK(state.pc == 0x00100044);
    CHECK(state.gpr[4].dwords[0] == 0x5678);
    CHECK(state.cop0[cop0::status] == (2u << 3 | cop0::status_ie));
    CHECK(host.target.running());
    CHECK(debug(host, debug_continue).status == Status::BadRequest);
    CHECK(debug(host, debug_step).status == Status::BadRequest);
    CHECK(debug(host, debug_registers, 0, frame).status == Status::BadRequest);

    // STOP ends a held program too.
    take_ee_exception(state, EeException::Break, 0x00100040, false);
    CHECK(debug(host, debug_state).held == 1);
    CHECK(status_of(host.ask(Type::Stop)) == Status::Ok);
    const Debugged after = debug(host, debug_state);
    CHECK(after.held == 0);
    CHECK(after.holds == 2);
    CHECK((after.running & 1) == 0);
}

TEST_CASE("target: a halt needs a program, and holds it at its next instruction") {
    Host host;
    CHECK(debug(host, debug_halt).status == Status::BadRequest);
    host.start();
    CHECK(debug(host, debug_halt).status == Status::Ok);
    // The machine's EE is in kernel mode, in the ROM: no instruction of a program's comes.
    host.target.run_slice();
    CHECK(debug(host, debug_state).held == 0);
    CHECK(host.target.ps2().ee.state().host_debug->hold_next);
}

TEST_CASE("target: the watch is kept, and said to be set") {
    Host host;
    const auto watch = [](u32 address, u32 mask) { return Writer{}.put(address).put(mask).take(); };
    CHECK((debug(host, debug_state).running >> 16 & 1) == 0);
    CHECK((debug(host, debug_watch, 2, watch(0x00200000, 0xFFFFFFFC)).running >> 16 & 1) == 1);
    const EeHostDebug& kept = *host.target.ps2().ee.state().host_debug;
    CHECK(kept.watch[cop0::bpc::control] == (cop0::bpc::dwe | cop0::bpc::due));
    CHECK(kept.watch[cop0::bpc::dab] == 0x00200000);
    CHECK(kept.watch[cop0::bpc::dabm] == 0xFFFFFFFC);
    // Through a new machine.
    host.start();
    CHECK(status_of(host.ask(Type::Stop)) == Status::Ok);
    CHECK(host.target.ps2().ee.state().host_debug->watch[cop0::bpc::dab] == 0x00200000);
    CHECK((debug(host, debug_watch, 0, watch(0, 0)).running >> 16 & 1) == 0);
    CHECK(debug(host, debug_watch, 8, watch(0, 0)).status == Status::BadRequest);
    CHECK(debug(host, debug_watch, 5, watch(0, 0)).status == Status::BadRequest); // No value
    CHECK(debug(host, 11).status == Status::BadRequest);
}

TEST_CASE("target: the registers a frame hasn't are given in its place") {
    Host host;
    EeState& state = host.target.ps2().ee.state();
    state.fpr[3] = 0x40490FDB;
    const Debugged extra = debug(host, debug_extra);
    REQUIRE(extra.frame.size() == 288);
    u32 f3 = 0, fcr0 = 0;
    std::memcpy(&f3, extra.frame.data() + 3 * 4, sizeof(f3));
    std::memcpy(&fcr0, extra.frame.data() + 34 * 4, sizeof(fcr0));
    CHECK(f3 == 0x40490FDB);
    CHECK(fcr0 == fcr0_value);
    const Debugged vu0 = debug(host, debug_vu0);
    REQUIRE(vu0.frame.size() == 640);
    u32 vf0_w = 0;
    std::memcpy(&vf0_w, vu0.frame.data() + 12, sizeof(vf0_w));
    CHECK(vf0_w == 0x3F800000);
    // Setting them is for a held program.
    CHECK(debug(host, 8, 0, extra.frame).status == Status::BadRequest);
    CHECK(debug(host, 10, 0, vu0.frame).status == Status::BadRequest);
}
