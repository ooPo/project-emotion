#include "target/target.h"

#include "target/sequence.h"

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

// DEBUG's flags, what its watch caught, and the exception codes a hold is told by.
constexpr u32 flag_hold = 1;  // An exception of the program's holds it
constexpr u32 flag_entry = 2; // The next program is held at its first instruction
constexpr u32 caught_load = 1, caught_store = 2;
constexpr u32 code_breakpoint = 9;
constexpr u32 cause_delay_slot = 1u << 31;
constexpr u32 cause_code_mask = 0x7C;

// The kernel starts OSDSYS here, with the machine fully set up: where a program is put in its
// place.
constexpr u32 osdsys_entry = 0x00100008;

constexpr Tick slice = Tick{2'949'120} * ticks_per_ee_cycle; // A hundredth of a second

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
    debug_.exception = [this](EeState& state, u32 exception) { watch_exception(state, exception); };
    debug_.hold = [this](EeState& state, u32 hit) {
        constexpr u32 watch_code = 23; // The exception code a host knows the watch by
        caught_ = hit == cop0::bpc::dwb   ? caught_store
                  : hit == cop0::bpc::drb ? caught_load
                                          : caught_;
        hold(state, hit != 0 ? watch_code : hold_code_, false);
    };
    renew();
}

void Target::renew() {
    // Made where it stays: a machine's parts know where it is, and it isn't to be moved.
    ps2_.reset();
    ps2_.reset(new Ps2(make_()));
    if (prepare_) {
        prepare_(*ps2_);
    }
    // The target's own memory, with the loop the EE waits in. It's no part of a saved state.
    own_ = std::make_unique<Memory>(own::size);
    ps2_->bus.map_memory(own::physical, *own_, Bus::Access::ReadWrite);
    ps2_->bus.write<u32>(own::physical, spin_branch);
    ps2_->bus.write<u32>(own::physical + 4, spin_slot);
    parked_ = false;
    if (!idle_.empty()) {
        ps2_->machine.load_state(idle_);
        parked_ = true;
        kept_ = idle_kept_;
    }
    fresh_ = true;
    running_ = false;
    ended_ = Ended::No;
    apply_pad();
    // The watch stays, as it's kept until it's set again; a hold doesn't.
    ps2_->ee.state().host_debug = &debug_;
    debug_.hold_next = false;
    debug_.value_hit = false;
    held_ = false;
    held_unsaid_ = false;
    // The host: device's files are the host's, asked for over the link.
    host_files_.emplace(ps2_->iop_bus, std::make_unique<LinkFiles>(link_));
    ps2_->iop.set_import_hook([this](IopState& state, std::string_view module, u32 index) {
        return host_files_->handle(state, module, index);
    });
}

bool Target::boot(Tick limit) {
    // Where the kernel is about to start OSDSYS, the EE is sent to wait instead, and what it
    // was at is kept: that's idle, and the machine is saved there for every program to start
    // from. The rest of the slice it was reached in goes by with the EE waiting.
    entry_seen_ = false;
    ps2_->ee.set_breakpoint(osdsys_entry, [this](EeState& state) {
        park(state);
        entry_seen_ = true;
    });
    while (!entry_seen_) {
        const Tick now = ps2_->machine.latest_time();
        if (now >= limit) {
            return false;
        }
        ps2_->machine.run_until((now / slice + 1) * slice);
    }
    idle_ = ps2_->machine.save_state();
    idle_kept_ = kept_;
    ps2_->gs.forget_privileged_writes(); // The boot's, as a new machine has none
    {
        const std::scoped_lock lock{printing_};
        printed_[0].clear();
        printed_[1].clear();
    }
    logging::info("target", "idle at cycle {}, kept in {} bytes",
                  ps2_->machine.latest_time() / ticks_per_ee_cycle, idle_.size());
    return true;
}

Target::Kept Target::keep(const EeState& state) const {
    return {state.gpr,
            state.hi,
            state.lo,
            state.sa,
            state.pc,
            state.next_pc,
            state.in_delay_slot,
            state.cop0[cop0::status],
            state.cop0[cop0::cause],
            state.cop0[cop0::epc],
            state.cop0[cop0::error_epc],
            state.cop0[cop0::bad_vaddr]};
}

void Target::set_status(EeState& state, u32 status) {
    change_ee_counting(state, [&] { state.cop0[cop0::status] = status; });
}

void Target::give_back(EeState& state, const Kept& kept) {
    constexpr u32 delay_slot = 1u << 31; // Cause's BD, the one bit of it an exception changes
    state.gpr = kept.gpr;
    state.hi = kept.hi;
    state.lo = kept.lo;
    state.sa = kept.sa;
    state.pc = kept.pc;
    state.next_pc = kept.next_pc;
    state.in_delay_slot = kept.in_delay_slot;
    set_status(state, kept.status);
    u32& cause = state.cop0[cop0::cause];
    constexpr u32 code_and_slot = delay_slot | 0x7C;
    cause = (cause & ~code_and_slot) | (kept.cause & code_and_slot);
    state.cop0[cop0::epc] = kept.epc;
    state.cop0[cop0::error_epc] = kept.error_epc;
    state.cop0[cop0::bad_vaddr] = kept.bad_vaddr;
}

void Target::park(EeState& state) {
    // In kernel mode, to run where only the kernel reaches, with interrupts as they were: the
    // kernel's handlers go on being called for as long as time moves.
    constexpr u32 mode = 3u << 3;
    kept_ = keep(state);
    parked_ = true;
    set_status(state, kept_.status & ~(mode | cop0::status_exl | cop0::status_erl));
    state.jump_to(own::spin);
}

u64 Target::capabilities() const {
    return capability::memory_ee | capability::memory_iop | capability::live | capability::run_ee |
           capability::host_files | capability::sequence | capability::call |
           capability::screenshot | capability::display | capability::pad | capability::debug |
           capability::deterministic | capability::reset;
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
    ps2_->gs.forget_privileged_writes(); // DISPLAY's are the program's
    // From idle, where the EE waits in OSDSYS's place. A machine with no kernel, as a test's
    // is, has nothing to start a program with, and only takes it as running.
    if (parked_ && !idle_.empty()) {
        give_back(ps2_->ee.state(), kept_);
        parked_ = false;
        launch(ps2_->ee.state());
    }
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
    if ((flags_ & flag_entry) != 0) {
        flags_ &= ~flag_entry;
        ps2_->ee.set_breakpoint(
            image->entry, [this](EeState& at_entry) { hold(at_entry, code_breakpoint, false); });
    }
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
    if (in_sequence_) {
        // A step that raises an exception ends the sequence. The kernel's calls are a called
        // function's to make.
        if (exception != static_cast<u32>(EeException::Syscall) && !sequence_fault_) {
            sequence_fault_ = true;
            fault_steps_ = state.gpr[own::steps_register].words[0];
            fault_results_end_ = state.gpr[own::result_register].words[0];
            set_status(state, state.cop0[cop0::status] & ~cop0::status_exl);
            state.jump_to(own::spin);
        }
        return;
    }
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
    if ((flags_ & flag_hold) != 0) {
        hold(state, 0, true);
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

Frame Target::sequence(const Frame& request) {
    constexpr Tick longest = Tick{25} * 294'912'000 * ticks_per_ee_cycle; // As a console's
    constexpr Tick first_step = 256 * ticks_per_ee_cycle;
    const auto assembled = assemble_sequence(request.payload);
    if (!assembled) {
        return reply_to(request, assembled.error());
    }
    // The code goes into the target's own memory through the bus, so that what was compiled
    // from the last sequence's is known to be gone.
    for (std::size_t i = 0; i < assembled->code.size(); ++i) {
        ps2_->bus.write<u32>(own::code - own::base + own::physical + static_cast<u32>(i) * 4,
                             assembled->code[i]);
    }
    const auto own_word = [this](u32 address) -> u32 {
        return ps2_->bus.read<u32>(address - own::base + own::physical);
    };
    ps2_->bus.write<u32>(own::done - own::base + own::physical, 0);

    // The EE is lent to it: from the program if one has it, or from where it waits.
    EeState& state = ps2_->ee.state();
    const bool was_parked = parked_;
    if (!was_parked) {
        park(state);
    }
    const u32 waiting_status = state.cop0[cop0::status];
    if (assembled->interrupts_off) {
        set_status(state, waiting_status & ~cop0::status_ie);
    }
    state.jump_to(own::code);
    in_sequence_ = true;
    sequence_fault_ = false;
    // In steps that lengthen, so a short sequence ends near its end and a long one doesn't
    // take for ever. Past its end the EE only waits.
    const Tick started = ps2_->machine.latest_time();
    Tick step = first_step;
    bool done = false;
    while (!done && !sequence_fault_ && ps2_->machine.latest_time() - started < longest) {
        ps2_->machine.run_until(ps2_->machine.latest_time() + step);
        step = std::min(step * 2, slice);
        done = own_word(own::done) != 0;
    }
    in_sequence_ = false;

    Status status = Status::Ok;
    u32 steps = 0;
    u32 results_end = own::results;
    if (sequence_fault_) {
        status = Status::Fault;
        steps = fault_steps_;
        results_end = fault_results_end_;
    } else if (!done) {
        // Still at it: what it has done is in its registers, unless a handler has them.
        status = Status::Timeout;
        steps = state.gpr[own::steps_register].words[0];
        results_end = state.gpr[own::result_register].words[0];
        state.jump_to(own::spin);
    } else {
        steps = own_word(own::steps_done);
        results_end = own_word(own::results_end);
        status = own_word(own::ended) == ended_timeout ? Status::Timeout : Status::Ok;
    }
    set_status(state, waiting_status);
    if (!was_parked) {
        give_back(state, kept_);
        parked_ = false;
    }

    // Each result is in a slot of 16 bytes, and its width's worth of that is sent.
    std::size_t made = 0;
    if (results_end >= own::results && (results_end - own::results) % own::result_slot == 0) {
        made = std::min<std::size_t>((results_end - own::results) / own::result_slot,
                                     assembled->widths.size());
    }
    Writer results;
    for (std::size_t i = 0; i < made; ++i) {
        const u32 slot = own::results - own::base + static_cast<u32>(i) * own::result_slot;
        results.put(own_->bytes().subspan(slot, assembled->widths[i]));
    }
    const std::vector<u8> bytes = results.take();
    Writer body;
    body.put(steps).put(static_cast<u32>(bytes.size())).put(std::span<const u8>{bytes});
    return reply_to(request, status, body.take());
}

Frame Target::screenshot(const Frame& request) {
    constexpr u32 as_shown = 0;
    constexpr u32 as_the_gs_reads = 0x100; // With the pixel storage mode added
    Reader reader{request.payload};
    const u32 which = reader.get<u32>();
    if (!reader.ok() || which != as_shown) {
        return reply_to(request, Status::BadRequest);
    }
    Writer body;
    if (request.payload.size() == sizeof(u32)) {
        // What's being shown, as the display's circuits make it: four bytes a pixel, red first.
        const GsFrame& frame = ps2_->gs.current_frame();
        if (frame.width > 0xFFFF || frame.height > 0xFFFF) {
            return reply_to(request, Status::Io);
        }
        body.put(static_cast<u16>(frame.width)).put(static_cast<u16>(frame.height)).put(u32{0});
        body.put(std::span<const u8>{reinterpret_cast<const u8*>(frame.pixels.data()),
                                     frame.pixels.size() * sizeof(u32)});
        return reply_to(request, Status::Ok, body.take());
    }
    // A rectangle of the GS's memory, read in a pixel storage mode as a program's own readback
    // would have it.
    const u32 base = reader.get<u32>();
    const u16 buffer_width = reader.get<u16>();
    const u16 format = reader.get<u16>();
    const u16 x = reader.get<u16>();
    const u16 y = reader.get<u16>();
    const u16 width = reader.get<u16>();
    const u16 height = reader.get<u16>();
    unsigned bytes = 0;
    switch (static_cast<Psm>(format)) {
    case Psm::Ct32:
    case Psm::Z32: bytes = 4; break;
    case Psm::Ct24:
    case Psm::Z24: bytes = 3; break;
    case Psm::Ct16:
    case Psm::Ct16s:
    case Psm::Z16:
    case Psm::Z16s: bytes = 2; break;
    default: break;
    }
    constexpr u32 most_base = 0x4000; // The GS's 4 MiB, in units of 64 words
    if (!reader.ok() || bytes == 0 || base >= most_base || buffer_width == 0 || buffer_width > 32 ||
        x + width > 2048 || y + height > 2048 ||
        u64{width} * height * bytes > largest_payload - 16) {
        return reply_to(request, Status::BadRequest);
    }
    const VramView view = ps2_->gs.vram().view(static_cast<Psm>(format), base, buffer_width * 64u);
    body.put(width).put(height).put(as_the_gs_reads + format);
    for (u32 row = 0; row < height; ++row) {
        for (u32 column = 0; column < width; ++column) {
            const u32 pixel = view.read(x + column, y + row);
            body.put(std::span<const u8>{reinterpret_cast<const u8*>(&pixel), bytes});
        }
    }
    return reply_to(request, Status::Ok, body.take());
}

Frame Target::display(const Frame& request) {
    Writer body;
    body.put(ps2_->gs.privileged_written()).put(ps2_->gs.privileged_writes());
    for (const u64 reg : ps2_->gs.privileged()) {
        body.put(reg);
    }
    return reply_to(request, Status::Ok, body.take());
}

void Target::apply_pad() {
    Pad& controller = ps2_->sio2.pad();
    for (u32 bit = 0; bit < 16; ++bit) {
        controller.set_button(static_cast<Pad::Button>(bit),
                              pad_set_ && (pad_buttons_ >> bit & 1) != 0);
    }
    const u8 centre = Pad::stick_centre;
    controller.set_stick(Pad::Stick::Right, pad_set_ ? pad_sticks_[0] : centre,
                         pad_set_ ? pad_sticks_[1] : centre);
    controller.set_stick(Pad::Stick::Left, pad_set_ ? pad_sticks_[2] : centre,
                         pad_set_ ? pad_sticks_[3] : centre);
}

Frame Target::pad(const Frame& request) {
    Reader reader{request.payload};
    const u8 port = reader.get<u8>();
    const u8 plugged = reader.get<u8>();
    const u16 buttons = reader.get<u16>();
    const auto sticks = reader.get<std::array<u8, 4>>();
    if (!reader.ok() || port > 1) {
        return reply_to(request, Status::BadRequest);
    }
    if (port != 0) {
        return reply_to(request, Status::Unsupported); // The machine has one controller
    }
    // The machine's controller is always there: one "put in" has these buttons down, and with
    // none put in it's left alone, nothing pressed.
    pad_set_ = plugged != 0;
    pad_buttons_ = buttons;
    pad_sticks_ = sticks;
    apply_pad();
    return reply_to(request, Status::Ok, Writer{}.put(u32{1}).put(ps2_->sio2.pad_polls()).take());
}

void Target::hold(EeState& state, u32 code, bool at_exception) {
    constexpr u32 mode = 3u << 3;
    kept_ = keep(state);
    if (at_exception) {
        // Taken back: the program goes on from where the exception would have returned to.
        kept_.pc = kept_.epc;
        kept_.next_pc = kept_.epc + 4;
        kept_.in_delay_slot = false;
        kept_.status &= ~cop0::status_exl;
        frame_cause_ = kept_.cause;
        frame_bad_address_ = kept_.bad_vaddr;
    } else {
        frame_cause_ = (kept_.cause & ~(cause_delay_slot | cause_code_mask)) | code << 2 |
                       (kept_.in_delay_slot ? cause_delay_slot : 0);
        frame_bad_address_ = debug_.watch[cop0::bpc::dab];
    }
    held_at_exception_ = at_exception;
    // The EE waits with interrupts off, so that nothing of the kernel's runs under the hold.
    parked_ = true;
    set_status(state,
               kept_.status & ~(mode | cop0::status_exl | cop0::status_erl | cop0::status_ie));
    state.jump_to(own::spin);
    held_ = true;
    held_unsaid_ = true;
    ++holds_;
}

std::vector<u8> Target::debug_frame() const {
    Writer frame;
    for (const u128& reg : kept_.gpr) {
        frame.put(reg);
    }
    // As an exception leaves them: EPC is the branch's for an instruction in its delay slot.
    frame.put(kept_.status | (held_at_exception_ ? cop0::status_exl : 0)).put(frame_cause_);
    frame.put(kept_.pc - (kept_.in_delay_slot ? 4 : 0)).put(frame_bad_address_);
    frame.put(kept_.hi.dwords[0]).put(kept_.lo.dwords[0]);
    return frame.take();
}

Frame Target::debug(const Frame& request) {
    enum What : u32 {
        state_of,
        set_flags,
        set_registers,
        go_on,
        step,
        halt,
        set_watch,
        extra,
        set_extra,
        vu0,
        set_vu0,
    };
    constexpr u32 watch_loads = 1, watch_stores = 2, watch_value = 4;
    constexpr std::array<u32, 11> vu0_controls{16, 17, 18, 20, 21, 22, 26, 27, 28, 29, 31};
    Reader reader{request.payload};
    const u32 what = reader.get<u32>();
    const u32 argument = reader.get<u32>();
    if (!reader.ok()) {
        return reply_to(request, Status::BadRequest);
    }
    EeState& state = ps2_->ee.state();
    const bool a_program = running_ && ended_ == Ended::No;
    std::vector<u8> rest = {};
    bool rest_given = false;
    switch (what) {
    case state_of: break;
    case set_flags: flags_ = argument & (flag_hold | flag_entry); break;
    case set_registers: {
        if (!held_) {
            return reply_to(request, Status::BadRequest);
        }
        const u32 was_at = kept_.pc - (kept_.in_delay_slot ? 4 : 0);
        for (u32 i = 0; i < 32; ++i) {
            const u128 value = reader.get<u128>();
            if (i != 0) {
                kept_.gpr[i] = value;
            }
        }
        const u32 status = reader.get<u32>();
        reader.get<u32>(); // Cause isn't the host's to set
        const u32 at = reader.get<u32>();
        reader.get<u32>();
        const u64 hi = reader.get<u64>();
        const u64 lo = reader.get<u64>();
        if (!reader.ok()) {
            return reply_to(request, Status::BadRequest);
        }
        kept_.status = status & ~(held_at_exception_ ? cop0::status_exl : 0);
        kept_.hi.dwords[0] = hi;
        kept_.lo.dwords[0] = lo;
        if (at != was_at) {
            kept_.pc = at;
            kept_.next_pc = at + 4;
            kept_.in_delay_slot = false;
        }
        break;
    }
    case go_on:
    case step:
        if (!held_) {
            return reply_to(request, Status::BadRequest);
        }
        give_back(state, kept_);
        parked_ = false;
        held_ = false;
        if (what == step) {
            // The instruction it's at is let by, and the next of the program's holds it.
            debug_.hold_next = true;
            debug_.pass = 1;
            hold_code_ = code_breakpoint;
        }
        break;
    case halt:
        if (!a_program) {
            return reply_to(request, Status::BadRequest);
        }
        if (!held_) {
            debug_.hold_next = true;
            debug_.pass = 0;
            hold_code_ = 0;
        }
        break;
    case set_watch: {
        const u32 address = reader.get<u32>();
        const u32 mask = reader.get<u32>();
        const bool by_value = (argument & watch_value) != 0;
        const u32 value = by_value ? reader.get<u32>() : 0;
        const u32 value_mask = by_value ? reader.get<u32>() : 0;
        if (!reader.ok() || argument > (watch_loads | watch_stores | watch_value)) {
            return reply_to(request, Status::BadRequest);
        }
        const bool any = (argument & (watch_loads | watch_stores)) != 0;
        debug_.watch = {};
        debug_.watch[cop0::bpc::control] = ((argument & watch_loads) != 0 ? cop0::bpc::dre : 0) |
                                           ((argument & watch_stores) != 0 ? cop0::bpc::dwe : 0) |
                                           (any && by_value ? cop0::bpc::dve : 0) |
                                           (any ? cop0::bpc::due : 0);
        debug_.watch[cop0::bpc::dab] = address;
        debug_.watch[cop0::bpc::dabm] = mask;
        debug_.watch[cop0::bpc::dvb] = value;
        debug_.watch[cop0::bpc::dvbm] = value_mask;
        debug_.value_hit = false;
        break;
    }
    case extra:
    case set_extra: {
        // What the EE waiting in the target's memory doesn't use is where the program left
        // it; HI, LO and the shift amount are kept with the program while it's held.
        u128& hi = parked_ ? kept_.hi : state.hi;
        u128& lo = parked_ ? kept_.lo : state.lo;
        u64& sa = parked_ ? kept_.sa : state.sa;
        if (what == set_extra) {
            if (!held_) {
                return reply_to(request, Status::BadRequest);
            }
            const auto fpr = reader.get<std::array<u32, 32>>();
            const u32 fcr31 = reader.get<u32>();
            const u32 acc = reader.get<u32>();
            reader.get<u32>(); // FCR0 is what it is
            const u32 shift = reader.get<u32>();
            const u64 hi1 = reader.get<u64>();
            const u64 lo1 = reader.get<u64>();
            if (!reader.ok()) {
                return reply_to(request, Status::BadRequest);
            }
            state.fpr = fpr;
            state.fcr31 = fcr31;
            state.acc = acc;
            sa = shift;
            hi.dwords[1] = hi1;
            lo.dwords[1] = lo1;
            break;
        }
        Writer more;
        more.put(state.fpr).put(state.fcr31).put(state.acc).put(fcr0_value);
        more.put(static_cast<u32>(sa)).put(hi.dwords[1]).put(lo.dwords[1]);
        std::array<u32, 32> cop0_registers = state.cop0;
        if (held_) {
            cop0_registers[cop0::status] =
                kept_.status | (held_at_exception_ ? cop0::status_exl : 0);
            cop0_registers[cop0::cause] = frame_cause_;
            cop0_registers[cop0::epc] = kept_.pc - (kept_.in_delay_slot ? 4 : 0);
            cop0_registers[cop0::bad_vaddr] = frame_bad_address_;
        }
        more.put(cop0_registers);
        rest = more.take();
        rest_given = true;
        break;
    }
    case vu0:
    case set_vu0: {
        VuRegisters& registers = ps2_->vector_units.vu0().registers();
        if (what == set_vu0) {
            if (!held_) {
                return reply_to(request, Status::BadRequest);
            }
            const auto vf = reader.get<std::array<VuVector, 32>>();
            const auto vi = reader.get<std::array<u32, 16>>();
            if (!reader.ok()) {
                return reply_to(request, Status::BadRequest);
            }
            for (u32 i = 1; i < 32; ++i) {
                registers.vf[i] = vf[i];
            }
            for (u32 i = 1; i < 16; ++i) {
                registers.vi[i] = static_cast<u16>(vi[i]);
            }
            break;
        }
        Writer more;
        more.put(registers.vf);
        for (const u16 vi : registers.vi) {
            more.put(u32{vi});
        }
        std::array<u32, 16> controls{};
        for (const u32 number : vu0_controls) {
            controls[number - 16] = ps2_->vector_units.read_control(number);
        }
        more.put(controls);
        rest = more.take();
        rest_given = true;
        break;
    }
    default: return reply_to(request, Status::BadRequest);
    }
    const bool watching = (debug_.watch[cop0::bpc::control] & EeHostDebug::watching) != 0;
    Writer body;
    body.put(u32{held_ ? 1u : 0u}).put(holds_).put(flags_);
    body.put((a_program ? 1u : 0u) | caught_ << 8 | (watching ? 1u << 16 : 0u));
    body.put(std::span<const u8>{rest_given ? rest : debug_frame()});
    return reply_to(request, Status::Ok, body.take());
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
    if (std::exchange(held_unsaid_, false)) {
        link_->send(event(Type::Held, {}));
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
    case Type::Sequence: link_->send(sequence(frame)); break;
    case Type::Screenshot: link_->send(screenshot(frame)); break;
    case Type::Display: link_->send(display(frame)); break;
    case Type::Pad: link_->send(pad(frame)); break;
    case Type::Debug: link_->send(debug(frame)); break;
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
