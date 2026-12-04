#include "target/target.h"

#include "ee/ee_state.h"
#include "iop/iop.h"

#include <algorithm>
#include <format>

namespace target {

namespace {

// The kernel starts OSDSYS here, with the machine fully set up: where a program is put in its
// place.
constexpr u32 osdsys_entry = 0x00100008;

constexpr Tick slice = Tick{2'949'120} * ticks_per_ee_cycle; // A hundredth of a second
constexpr unsigned slices_a_checkpoint = 100;

} // namespace

Target::Target(Make make, std::string machine, Prepare prepare)
    : make_{std::move(make)}, prepare_{std::move(prepare)}, machine_{std::move(machine)} {
    renew();
}

void Target::renew() {
    // Made where it stays: a machine's parts know where it is, and it isn't to be moved.
    ps2_.reset();
    ps2_.reset(new Ps2(make_()));
    if (prepare_) {
        prepare_(*ps2_);
    }
    if (!idle_.empty()) {
        ps2_->machine.load_state(idle_);
    }
}

bool Target::boot(Tick limit) {
    // The first time through finds the slice the kernel reaches OSDSYS in, keeping the state
    // from every hundredth slice. The second goes from the last of those to that slice's start,
    // which is the state kept: a little before OSDSYS, and the same each time.
    const auto watch_entry = [this] {
        entry_seen_ = false;
        ps2_->ee.set_breakpoint(osdsys_entry, [this](EeState&) { entry_seen_ = true; });
    };
    std::vector<u8> checkpoint;
    Tick before = 0;
    watch_entry();
    for (Tick at = 0; !entry_seen_; at += slice) {
        if (at >= limit) {
            return false;
        }
        if (at != 0 && (at / slice) % slices_a_checkpoint == 0) {
            checkpoint = ps2_->machine.save_state();
        }
        before = at;
        ps2_->machine.run_until(at + slice);
    }
    for (;;) {
        idle_ = checkpoint;
        renew();
        watch_entry();
        ps2_->machine.run_until(before);
        std::vector<u8> state = ps2_->machine.save_state();
        if (!entry_seen_) {
            idle_ = std::move(state);
            break;
        }
        // Saving runs a little further, and it ran into OSDSYS: a slice earlier, then.
        if (before < slice) {
            return false;
        }
        before -= slice;
    }
    renew();
    return true;
}

u64 Target::capabilities() const {
    return capability::deterministic | capability::reset;
}

std::string Target::identity() {
    Ps2& ps2 = *ps2_;
    std::string text;
    const auto line = [&text](std::string_view key, std::string_view value) {
        text += std::format("{}={}\n", key, value);
    };
    line("stub", "Project Emotion");
    line("machine", machine_);
    // What DETERMINISTIC covers: a request made while a program runs lands wherever the
    // machine has got to, which the host's timing decides (docs/ps2mcp-target.md).
    line("deterministic", "from_idle_or_held");
    line("starts_from", idle_.empty() ? "reset" : "saved_state");
    line("ee_prid", std::format("{:#x}", ps2.ee.state().cop0[cop0::prid]));
    line("ee_fcr0", std::format("{:#x}", fcr0_value));
    const u64 csr = ps2.bus.read<u64>(0x12001000);
    line("gs_revision", std::format("{:#x}", (csr >> 16) & 0xFF));
    line("gs_id", std::format("{:#x}", (csr >> 24) & 0xFF));
    if (const u8* rom = ps2.bus.host(ps2_rom_base)) {
        line("romver", rom_version({rom, ps2_rom_size}));
    }
    line("iop_prid", std::format("{:#x}", iop_cop0::prid_value));
    line("ee_ram", std::to_string(ps2_ram_size));
    line("iop_ram", std::to_string(ps2_iop_ram_size));
    return text;
}

Frame Target::hello(const Frame& request) {
    Reader reader{request.payload};
    const u16 major = reader.get<u16>();
    reader.get<u16>();
    if (!reader.ok() || major > protocol_major) {
        return reply_to(request, Status::BadRequest);
    }
    Writer body;
    body.put(protocol_major).put(protocol_minor).put(kind_emulator).put(capabilities());
    body.text(identity());
    return reply_to(request, Status::Ok, body.take());
}

void Target::receive(const Frame& frame) {
    if (!frame.is_request() || link_ == nullptr) {
        return;
    }
    closing_ = false;
    switch (frame.type) {
    case Type::Hello: link_->send(hello(frame)); break;
    case Type::Ping: link_->send(reply_to(frame, Status::Ok, frame.payload)); break;
    case Type::Reset:
        // The reply first, and then the link closes, as the protocol has a target do.
        link_->send(reply_to(frame, Status::Ok));
        renew();
        closing_ = true;
        break;
    default: link_->send(reply_to(frame, Status::Unsupported)); break;
    }
}

std::string rom_version(std::span<const u8> rom) {
    // The ROM's directory is a list of entries of 16 bytes, a name of ten and two sizes, found
    // by its first, RESET; the files follow one another from the ROM's start, each rounded up to
    // 16 bytes.
    constexpr std::size_t entry = 16;
    constexpr std::string_view first = "RESET";
    constexpr std::string_view wanted = "ROMVER";
    const auto name_is = [&rom](std::size_t at, std::string_view name) {
        return std::equal(name.begin(), name.end(),
                          rom.begin() + static_cast<std::ptrdiff_t>(at)) &&
               rom[at + name.size()] == 0;
    };
    const auto size_of = [&rom](std::size_t at) {
        u32 size = 0;
        std::memcpy(&size, rom.data() + at + 12, sizeof(size));
        return size;
    };
    for (std::size_t directory = 0; directory + entry <= rom.size(); directory += entry) {
        if (!name_is(directory, first)) {
            continue;
        }
        std::size_t file = 0;
        for (std::size_t at = directory; at + entry <= rom.size() && rom[at] != 0; at += entry) {
            const std::size_t size = size_of(at);
            if (name_is(at, wanted) && file + size <= rom.size()) {
                std::string text{reinterpret_cast<const char*>(rom.data() + file), size};
                while (!text.empty() &&
                       (text.back() == '\n' || text.back() == '\r' || text.back() == 0)) {
                    text.pop_back();
                }
                return text;
            }
            file += (size + 15) & ~std::size_t{15};
        }
        break;
    }
    return {};
}

} // namespace target
