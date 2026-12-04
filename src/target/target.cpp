#include "target/target.h"

#include "common/log.h"
#include "ee/ee_exceptions.h"
#include "ee/ee_mmu.h"
#include "ee/ee_state.h"
#include "iop/iop.h"
#include "machine/elf.h"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <format>

namespace target {

namespace {

// The kernel starts OSDSYS here, with the machine fully set up: where a program is put in its
// place.
constexpr u32 osdsys_entry = 0x00100008;

constexpr Tick slice = Tick{2'949'120} * ticks_per_ee_cycle; // A hundredth of a second
constexpr unsigned slices_a_checkpoint = 100;

} // namespace

namespace {

// IOMAN's flags for an open, as a PS2 program gives them.
constexpr u32 guest_read = 0x0001;
constexpr u32 guest_write = 0x0002;
constexpr u32 guest_append = 0x0100;
constexpr u32 guest_create = 0x0200;
constexpr u32 guest_truncate = 0x0400;
constexpr s32 guest_not_found = -2;
constexpr s32 guest_io_error = -5;

// The reply's status, and its body left in `reader`. A link that's down is an IO error.
Status status_of(const std::optional<Frame>& reply, Reader& reader) {
    if (!reply) {
        return Status::Io;
    }
    reader = Reader{reply->payload};
    const auto status = static_cast<Status>(reader.get<s32>());
    return reader.ok() ? status : Status::Io;
}

// The host's files, for the machine's host: device.
class LinkFiles : public HostFileStore {
public:
    explicit LinkFiles(Link*& link) : link_{link} {}

    s32 open(const std::string& name, u32 flags) override {
        u32 wanted = 0;
        wanted |= (flags & guest_read) != 0 ? file_read : 0;
        wanted |= (flags & guest_write) != 0 ? file_write : 0;
        wanted |= (flags & guest_append) != 0 ? file_append : 0;
        wanted |= (flags & guest_create) != 0 ? file_create : 0;
        wanted |= (flags & guest_truncate) != 0 ? file_truncate : 0;
        Reader body{{}};
        const Status status =
            ask(Type::FileOpen, Writer{}.put(wanted).text(name).put(u8{0}).take(), body);
        if (status != Status::Ok) {
            return status == Status::NotFound ? guest_not_found : guest_io_error;
        }
        return body.get<s32>();
    }
    void close(s32 handle) override {
        Reader body{{}};
        ask(Type::FileClose, Writer{}.put(handle).take(), body);
    }
    std::vector<u8> read(s32 handle, u32 size) override {
        std::vector<u8> data;
        while (data.size() < size) {
            Reader body{{}};
            const u32 more = std::min<u32>(size - static_cast<u32>(data.size()), most_a_read);
            if (ask(Type::FileRead, Writer{}.put(handle).put(more).take(), body) != Status::Ok) {
                break;
            }
            const std::span<const u8> got = body.rest();
            if (got.empty()) {
                break;
            }
            data.insert(data.end(), got.begin(), got.end());
        }
        return data;
    }
    s32 write(s32 handle, std::span<const u8> data) override {
        Reader body{{}};
        if (ask(Type::FileWrite, Writer{}.put(handle).put(data).take(), body) != Status::Ok) {
            return guest_io_error;
        }
        return static_cast<s32>(body.get<u32>());
    }
    s32 seek(s32 handle, s32 offset, s32 origin) override {
        Reader body{{}};
        const auto from = static_cast<u32>(std::clamp(origin, 0, 2));
        if (ask(Type::FileSeek, Writer{}.put(handle).put(offset).put(from).take(), body) !=
            Status::Ok) {
            return guest_io_error;
        }
        return body.get<s32>();
    }

private:
    static constexpr u32 most_a_read = 1024 * 1024;

    Status ask(Type type, std::vector<u8> payload, Reader& body) {
        if (link_ == nullptr) {
            return Status::Io;
        }
        reply_ = link_->ask(type, std::move(payload));
        return status_of(reply_, body);
    }

    Link*& link_;                // The target's, which changes as hosts come and go
    std::optional<Frame> reply_; // Kept while its body is read
};

} // namespace

Target::Target(Make make, std::string machine, Prepare prepare)
    : make_{std::move(make)}, prepare_{std::move(prepare)}, machine_{std::move(machine)} {
    exception_watch_ = [this](EeState& state, u32 exception) { watch_exception(state, exception); };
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
    fresh_ = true;
    running_ = false;
    ended_ = Ended::No;
    ps2_->ee.state().exception_watch = &exception_watch_;
    // The host: device's files are the host's, asked for over the link.
    host_files_.emplace(ps2_->iop_bus, std::make_unique<LinkFiles>(link_));
    ps2_->iop.set_import_hook([this](IopState& state, std::string_view module, u32 index) {
        return host_files_->handle(state, module, index);
    });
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
    // The machine that was saved goes on from there as one that loads the state would.
    logging::info("target", "idle at cycle {}, kept in {} bytes",
                  ps2_->machine.latest_time() / ticks_per_ee_cycle, idle_.size());
    return true;
}

u64 Target::capabilities() const {
    return capability::memory_ee | capability::memory_iop | capability::live | capability::run_ee |
           capability::host_files | capability::deterministic | capability::reset;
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

std::optional<Target::Place> Target::place(u8 space, u32 address, bool write) {
    constexpr u32 physical_mask = 0x1FFFFFFF;
    if (space == space_iop) {
        // The IOP has no TLB: its segments are all the same memory.
        const u32 physical = address & physical_mask;
        return ps2_->iop_bus.mapped(physical) ? std::optional{Place{&ps2_->iop_bus, physical}}
                                              : std::nullopt;
    }
    // As the kernel would reach it, whatever mode the EE is in at the moment: kseg0 and kseg1
    // straight to memory, and the rest through the TLB as it stands.
    EeState& state = ps2_->ee.state();
    u32& status = state.cop0[cop0::status];
    const u32 kept = status;
    constexpr u32 mode = 3u << 3;
    status &= ~(mode | cop0::status_exl | cop0::status_erl);
    u32 hint = 0;
    const auto found = translate_ee(state, address, write ? EeAccess::Store : EeAccess::Load, hint);
    status = kept;
    if (!found) {
        return std::nullopt;
    }
    if (found->scratchpad) {
        return Place{nullptr, found->address};
    }
    return ps2_->bus.mapped(found->address) ? std::optional{Place{&ps2_->bus, found->address}}
                                            : std::nullopt;
}

namespace {

// One access of exactly T's width, as a device sees one of the processor's own.
template <class T> void access(Bus& bus, u32 address, bool write, u8* data) {
    T value;
    if (write) {
        std::memcpy(&value, data, sizeof(T));
        bus.write<T>(address, value);
    } else {
        value = bus.read<T>(address);
        std::memcpy(data, &value, sizeof(T));
    }
}

} // namespace

Frame Target::memory(const Frame& request, bool write) {
    Reader reader{request.payload};
    const u8 space = reader.get<u8>();
    const u8 width = reader.get<u8>();
    reader.get<u16>();
    const u32 address = reader.get<u32>();
    const u32 count = reader.get<u32>();
    const std::span<const u8> given = reader.rest();
    const bool a_width = width == 0 || width == 1 || width == 2 || width == 4 || width == 8 ||
                         (width == 16 && space == space_ee);
    const u64 size = u64{count} * (width == 0 ? 1 : width);
    if (!reader.ok() || !a_width || space > space_iop || size > largest_payload - sizeof(s32) ||
        (write && given.size() != size)) {
        return reply_to(request, Status::BadRequest);
    }
    if ((width != 0 && address % width != 0) || u64{address} + size > (u64{1} << 32)) {
        return reply_to(request, Status::BadAddress);
    }
    std::vector<u8> data(given.begin(), given.end());
    data.resize(size);

    const u32 step = width == 0 ? 1 : width;
    for (u64 done = 0; done < size; done += step) {
        const u32 at = address + static_cast<u32>(done);
        const auto where = place(space, at, write);
        if (!where) {
            return reply_to(request, Status::BadAddress);
        }
        u8* const here = data.data() + done;
        if (where->bus == nullptr) {
            EeState& state = ps2_->ee.state();
            if (where->address + step > state.scratchpad.size()) {
                return reply_to(request, Status::BadAddress);
            }
            u8* const pad = state.scratchpad.data() + where->address;
            write ? std::memcpy(pad, here, step) : std::memcpy(here, pad, step);
            continue;
        }
        Bus& bus = *where->bus;
        switch (width) {
        case 0:
            // A block is memory's, and touches no device. A write still goes by the bus, which
            // is how code that was compiled learns it has been written over.
            if (bus.host(where->address) == nullptr || (write && !bus.writable(where->address))) {
                return reply_to(request, Status::BadAddress);
            }
            access<u8>(bus, where->address, write, here);
            break;
        case 1: access<u8>(bus, where->address, write, here); break;
        case 2: access<u16>(bus, where->address, write, here); break;
        case 4: access<u32>(bus, where->address, write, here); break;
        case 8: access<u64>(bus, where->address, write, here); break;
        default: access<u128>(bus, where->address, write, here); break;
        }
    }
    return write ? reply_to(request, Status::Ok) : reply_to(request, Status::Ok, std::move(data));
}

std::expected<std::vector<u8>, Status> Target::fetch(std::string_view path) {
    constexpr u32 most_a_read = 1024 * 1024;
    Reader body{{}};
    std::optional<Frame> reply =
        link_->ask(Type::FileOpen, Writer{}.put(file_read).text(path).put(u8{0}).take());
    if (const Status status = status_of(reply, body); status != Status::Ok) {
        return std::unexpected{status};
    }
    const s32 file = body.get<s32>();
    std::vector<u8> data;
    for (;;) {
        reply = link_->ask(Type::FileRead, Writer{}.put(file).put(most_a_read).take());
        if (const Status status = status_of(reply, body); status != Status::Ok) {
            link_->ask(Type::FileClose, Writer{}.put(file).take());
            return std::unexpected{status};
        }
        const std::span<const u8> got = body.rest();
        if (got.empty()) {
            break;
        }
        data.insert(data.end(), got.begin(), got.end());
    }
    link_->ask(Type::FileClose, Writer{}.put(file).take());
    return data;
}

Frame Target::run(const Frame& request) {
    constexpr std::array<u8, 4> elf_magic{0x7F, 'E', 'L', 'F'};
    constexpr std::string_view host_device = "host:";
    constexpr u8 processor_ee = 0;
    Reader reader{request.payload};
    const u8 processor = reader.get<u8>();
    reader.get<u8>();
    const u16 count = reader.get<u16>();
    std::vector<std::string> arguments;
    for (u16 i = 0; i < count; ++i) {
        arguments.emplace_back(reader.text());
    }
    if (!reader.ok() || count == 0) {
        return reply_to(request, Status::BadRequest);
    }
    if (processor != processor_ee) {
        return reply_to(request, Status::Unsupported); // A module for the IOP
    }
    if (running_) {
        return reply_to(request, Status::Busy);
    }
    // Only the host's files so far: a disc's or a memory card's would be the kernel's to load.
    if (!arguments[0].starts_with(host_device)) {
        return reply_to(request, Status::NotFound);
    }
    auto file = fetch(arguments[0]);
    if (!file) {
        return reply_to(request, file.error());
    }
    if (file->size() < elf_magic.size() ||
        !std::equal(elf_magic.begin(), elf_magic.end(), file->begin())) {
        return reply_to(request, Status::BadRequest);
    }
    // Every program starts from the same machine.
    if (!fresh_) {
        renew();
    }
    {
        // What was printed before it, while the machine booted, isn't the program's.
        const std::scoped_lock lock{printing_};
        printed_[0].clear();
        printed_[1].clear();
    }
    program_ = std::move(*file);
    arguments_ = std::move(arguments);
    fresh_ = false;
    running_ = true;
    unasked_ = 0;
    refill_taken_ = 0;
    common_taken_ = 0;
    ps2_->ee.set_breakpoint(osdsys_entry, [this](EeState& state) { launch(state); });
    return reply_to(request, Status::Ok);
}

void Target::launch(EeState& state) {
    // In OSDSYS's place: the program is put in memory, and the kernel is asked to start it as
    // a loader on a console asks, with ExecPS2, so that its arguments and its thread are the
    // kernel's doing. The call is made as if the instruction here had been a SYSCALL.
    constexpr u32 exec_ps2 = 7;
    constexpr u32 arguments_at = 0x01FF0000; // High in memory, where no program is loaded
    constexpr u32 v1 = 3, a0 = 4, a1 = 5, a2 = 6, a3 = 7;
    const auto image = load_elf(program_, ps2_->bus);
    if (!image) {
        logging::warn("target", "the program can't be loaded: {}", image.error());
        ended_ = Ended::Exit;
        exit_code_ = -1;
        return;
    }
    const auto count = static_cast<u32>(arguments_.size());
    u32 text_at = arguments_at + count * 4;
    for (u32 i = 0; i < count; ++i) {
        ps2_->bus.write<u32>(arguments_at + i * 4, text_at);
        for (const char c : arguments_[i]) {
            ps2_->bus.write<u8>(text_at++, static_cast<u8>(c));
        }
        ps2_->bus.write<u8>(text_at++, 0);
    }
    const auto set = [&state](u32 reg, u32 value) {
        state.gpr[reg].dwords[0] = static_cast<u64>(static_cast<s64>(static_cast<s32>(value)));
    };
    set(v1, exec_ps2);
    set(a0, image->entry);
    set(a1, 0); // The program's start sets its own $gp
    set(a2, count);
    set(a3, arguments_at);
    take_ee_exception(state, EeException::Syscall, osdsys_entry, false);
}

void Target::watch_exception(EeState& state, u32 exception) {
    constexpr u32 code_mask = 0x1F;
    constexpr u32 refill = 0x100;
    constexpr u32 v1 = 3, a0 = 4;
    // The kernel's calls a program ends by and takes exceptions by.
    constexpr s32 call_exit = 4;
    constexpr s32 call_set_refill_handler = 13;
    constexpr s32 call_set_common_handler = 14;
    if (!running_ || ended_ != Ended::No) {
        return;
    }
    const u32 code = exception & code_mask;
    if (exception == static_cast<u32>(EeException::Syscall)) {
        const s32 call = std::abs(static_cast<s32>(state.gpr[v1].words[0]));
        const u32 argument = state.gpr[a0].words[0];
        if (call == call_exit) {
            ended_ = Ended::Exit;
            exit_code_ = static_cast<s32>(argument);
        } else if (call == call_set_refill_handler) {
            refill_taken_ |= 1u << (argument & code_mask);
        } else if (call == call_set_common_handler) {
            common_taken_ |= 1u << (argument & code_mask);
        }
        return;
    }
    // An exception the program hasn't asked for is the end of it. The record is made here,
    // as the exception has left things.
    if ((((exception & refill) != 0 ? refill_taken_ : common_taken_) >> code & 1) != 0) {
        return;
    }
    Writer record;
    record.put(u32{0}); // The EE, and three reserved
    record.put(state.cop0[cop0::cause]).put(state.cop0[cop0::epc]);
    record.put(state.cop0[cop0::bad_vaddr]).put(state.cop0[cop0::status]);
    for (const u128& reg : state.gpr) {
        record.put(reg);
    }
    exception_ = record.take();
    ended_ = Ended::Exception;
}

Frame Target::stop(const Frame& request) {
    // Nothing of the program is left: the machine is the idle one again.
    if (!fresh_) {
        renew();
    }
    return reply_to(request, Status::Ok);
}

void Target::tty(u8 source, std::string_view line) {
    const std::scoped_lock lock{printing_};
    std::string& text = printed_[source != 0 ? 1 : 0];
    text += line;
    text += '\n';
}

void Target::run_slice() {
    if (!running_) {
        return;
    }
    const Tick now = ps2_->machine.latest_time();
    ps2_->machine.run_until((now / slice + 1) * slice);
    unasked_ += slice;
    if (link_ == nullptr) {
        return;
    }
    for (u8 source = 0; source < 2; ++source) {
        std::string text;
        {
            const std::scoped_lock lock{printing_};
            text = std::exchange(printed_[source], {});
        }
        if (!text.empty()) {
            link_->send(event(Type::Tty, Writer{}.put(u32{source}).text(text).take()));
        }
    }
    if (ended_ == Ended::Exit) {
        link_->send(event(Type::Exit, Writer{}.put(exit_code_).take()));
    } else if (ended_ == Ended::Exception) {
        link_->send(event(Type::Exception, exception_));
    }
    // The machine stands as the program left it, to be looked at, until the next is run.
    running_ = running_ && ended_ == Ended::No;
}

void Target::receive(const Frame& frame) {
    if (!frame.is_request() || link_ == nullptr) {
        return;
    }
    closing_ = false;
    unasked_ = 0;
    switch (frame.type) {
    case Type::Hello: link_->send(hello(frame)); break;
    case Type::Ping: link_->send(reply_to(frame, Status::Ok, frame.payload)); break;
    case Type::Read: link_->send(memory(frame, false)); break;
    case Type::Write: link_->send(memory(frame, true)); break;
    case Type::Run: link_->send(run(frame)); break;
    case Type::Stop: link_->send(stop(frame)); break;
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
