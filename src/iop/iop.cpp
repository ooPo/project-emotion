#include "iop/iop.h"

#include "common/bits.h"
#include "common/usage.h"

#include <format>
#include <utility>

namespace {

constexpr u32 reset_vector = 0xBFC00000;
constexpr u32 physical_mask = 0x1FFFFFFF;
constexpr u32 kseg2_start = 0xC0000000;

constexpr u32 exception_interrupt = 0;
constexpr u32 exception_address_load = 4;
constexpr u32 exception_address_store = 5;
constexpr u32 exception_syscall = 8;
constexpr u32 exception_break = 9;
constexpr u32 exception_reserved = 10;
constexpr u32 exception_overflow = 12;

struct GuestException {
    u32 code;
};

[[noreturn]] void raise(u32 code) {
    throw GuestException{code};
}

constexpr u32 sign_extend_16(u32 value) {
    return static_cast<u32>(sign_extend<16>(value & 0xFFFF));
}

void take_exception(IopState& state, u32 code, u32 address, bool in_delay_slot) {
    u32& status = state.cop0[iop_cop0::status];
    u32& cause = state.cop0[iop_cop0::cause];

    // Status keeps a three-level stack of its mode and interrupt enable bits.
    status = (status & ~0x3Fu) | ((status & 0xF) << 2);
    cause = with_bits(cause, 6, 2, code);
    cause = in_delay_slot ? cause | iop_cop0::cause_bd : cause & ~iop_cop0::cause_bd;
    state.cop0[iop_cop0::epc] = in_delay_slot ? address - 4 : address;

    const bool bootstrap = (status & iop_cop0::status_bev) != 0;
    state.jump_to(bootstrap ? 0xBFC00180 : 0x80000080);
}

// The registers an instruction reads, a bit each, for IopTiming.
u32 registers_read(u32 raw) {
    const u32 opcode = bits(raw, 31, 26);
    const u32 rs = 1u << bits(raw, 25, 21);
    const u32 rt = 1u << bits(raw, 20, 16);
    u32 reads = 0;
    // clang-format off
    switch (opcode) {
    case 0x00:
        switch (bits(raw, 5, 0)) {
        case 0x00: case 0x02: case 0x03: reads = rt; break;          // Shifts by sa
        case 0x08: case 0x09: case 0x11: case 0x13: reads = rs; break; // JR, JALR, MTHI, MTLO
        case 0x0C: case 0x0D: case 0x10: case 0x12: break;          // SYSCALL, BREAK, MFHI, MFLO
        default: reads = rs | rt; break;
        }
        break;
    case 0x01: case 0x06: case 0x07: reads = rs; break; // Branches on one register
    case 0x02: case 0x03: case 0x0F: break;             // J, JAL, LUI
    case 0x04: case 0x05: reads = rs | rt; break;       // BEQ, BNE
    case 0x10: reads = bits(raw, 25, 21) == 0x04 ? rt : 0; break; // MTC0
    case 0x22: case 0x26: reads = rs | rt; break;       // LWL, LWR
    default:
        // Immediate arithmetic and loads read rs; stores read rs and rt.
        reads = opcode >= 0x28 ? rs | rt : rs;
        break;
    }
    // clang-format on
    return reads & ~1u;
}

bool interrupt_pending(const IopState& state) {
    const u32 status = state.cop0[iop_cop0::status];
    return (status & iop_cop0::status_interrupt_enable) != 0 &&
           (status & state.cop0[iop_cop0::cause] & iop_cop0::interrupt_mask) != 0;
}

} // namespace

void IopState::reset() {
    gpr = {};
    hi = 0;
    lo = 0;
    pending_load_register = 0;
    pending_load_value = 0;
    cop0 = {};
    cop0[iop_cop0::status] = iop_cop0::status_bev;
    cop0[iop_cop0::prid] = iop_cop0::prid_value;
    jump_to(reset_vector);
}

u64 IopInterpreter::run(IopState& state, u64 max_cycles) {
    remaining_cycles_ = max_cycles;
    ended_idle_ = false;
    skipped_cycles_ = 0;

    while (remaining_cycles_ > 0) {
        if (owed_cycles_ != 0) {
            const u64 paid = std::min(owed_cycles_, remaining_cycles_);
            owed_cycles_ -= paid;
            remaining_cycles_ -= paid;
            elapsed_cycles_ += paid;
            continue;
        }
        --remaining_cycles_;
        ++elapsed_cycles_;
        step(state);
    }
    return take_elapsed_cycles();
}

// An instruction's waits, spent from this run's budget, and any beyond it owed to the next run's.
void IopInterpreter::charge(u32 cycles) {
    const u64 paid = std::min<u64>(cycles, remaining_cycles_);
    remaining_cycles_ -= paid;
    elapsed_cycles_ += paid;
    owed_cycles_ += cycles - paid;
}

// A jump to itself over a NOP can only end with an interrupt, which only arrives between time
// slices, so the rest of this slice can be spent at once.
void IopInterpreter::skip_idle_loop(IopState& state, u32 jump_address) {
    if (state.next_pc != jump_address || watched(jump_address) ||
        load<u32>(state, jump_address + 4) != 0) {
        return;
    }

    skipped_cycles_ = remaining_cycles_;
    elapsed_cycles_ += remaining_cycles_;
    timing_.pass(remaining_cycles_);
    remaining_cycles_ = 0;
    ended_idle_ = true;
}

// The census of what's asked of the BIOS (common/usage.h): a call through an import, by the
// library, its version and the export's number, and by the module that calls, as a hash of
// everything it imports. A module's import tables lie one after another and are the same in
// memory as in its file, so the hash says whose call it is: a module in the ROM, whose tables
// can be read there, or one the program brought. An open is counted again by its device, and
// by its file in the ROM.
void IopInterpreter::note_import(IopState& state, u32 table, const char* library, u32 index) {
    constexpr u32 magic = 0x41E00000;
    constexpr u32 header = 20; // The magic, a zero, the version and eight letters of name
    constexpr u32 most_stubs = 512;
    constexpr u32 most_tables = 64;
    const auto word = [&](u32 address) { return load<u32>(state, address); };
    // Where a table's stubs end, at the two zero words after them.
    const auto end_of = [&](u32 start) {
        u32 at = start + header;
        for (u32 i = 0; i < most_stubs && (word(at) != 0 || word(at + 4) != 0); ++i) {
            at += 8;
        }
        return at;
    };

    // Back to the module's first table: the one before ends where this begins.
    u32 first = table;
    for (u32 tables = 0; tables < most_tables; ++tables) {
        u32 before = 0;
        for (u32 stubs = 0; stubs < most_stubs && before == 0; ++stubs) {
            const u32 candidate = first - 8 - stubs * 8 - header;
            if (word(candidate) == magic && end_of(candidate) + 8 == first) {
                before = candidate;
            }
        }
        if (before == 0) {
            break;
        }
        first = before;
    }

    u64 hash = 0xCBF29CE484222325; // FNV-1a
    const auto mix = [&](u32 value) { hash = (hash ^ value) * 0x100000001B3; };
    u32 at = first;
    for (u32 tables = 0; tables < most_tables && word(at) == magic; ++tables) {
        // The version and the name. The header's other bits are the linker's once it's linked.
        mix(word(at + 8) & 0xFFFF);
        mix(word(at + 12));
        mix(word(at + 16));
        const u32 end = end_of(at);
        for (u32 stub = at + header; stub < end; stub += 8) {
            mix(word(stub + 4) & 0xFFFF);
        }
        at = end + 8;
    }
    const u32 version = word(table + 8) & 0xFFFF;
    const std::string_view name{library};
    const bool opens = index == 4 && (name == "ioman" || name == "iomanx" || name == "iomanX");
    std::string path;
    if (opens) {
        for (u32 letter = 0; letter < 48; ++letter) {
            const char next = static_cast<char>(load<u8>(state, state.gpr[4] + letter));
            if (next <= ' ' || next > '~') {
                break;
            }
            path += next;
        }
        // The first file opened on the disc that isn't its SYSTEM.CNF is the game's program,
        // opened by the BIOS's loader: from here on what's asked is the game's.
        if (usage::before_program() && path.starts_with("cdrom") &&
            path.find("SYSTEM.CNF") == std::string::npos) {
            usage::program_opened();
        }
    }
    const bool before = usage::before_program();
    usage::note(before ? "bios.before.import" : "bios.import",
                hash * 31 + (u64{table - first} << 20) + index, [&] {
                    return std::format("{} {}.{} {} {:016x}", library, version >> 8, version & 0xFF,
                                       index, hash);
                });

    if (!opens) {
        return;
    }
    const std::size_t colon = path.find(':');
    if (colon == std::string::npos) {
        path = "(no device)";
    } else if (!path.starts_with("rom")) {
        path.resize(colon + 1);
    }
    usage::note(before ? "bios.before.open" : "bios.open", std::hash<std::string>{}(path),
                [&] { return path; });
}

// Stubs are two words each, and follow a header that names the module they import from.
void IopInterpreter::run_import_hook(IopState& state, u32 address, u32 index) {
    constexpr u32 import_magic = 0x41E00000;
    constexpr u32 name_offset = 12;
    constexpr u32 name_size = 8;
    constexpr u32 most_stubs = 256;

    const u32 stub = address - 4;

    for (u32 i = 1; i <= most_stubs; ++i) {
        const u32 word = stub - i * 4;

        if (load<u32>(state, word) == import_magic) {
            std::array<char, name_size + 1> name{};
            for (u32 at = 0; at < name_size; ++at) {
                name[at] = static_cast<char>(load<u8>(state, word + name_offset + at));
            }
            if (usage::enabled()) [[unlikely]] {
                note_import(state, word, name.data(), index);
            }
            if (import_hook_ && import_hook_(state, name.data(), index)) {
                state.jump_to(state.gpr[31]);
            }
            return;
        }
    }
}

u64 IopInterpreter::take_elapsed_cycles() {
    return std::exchange(elapsed_cycles_, 0);
}

void IopInterpreter::write_register(IopState& state, u32 reg, u32 value) {
    if (reg != 0) {
        state.gpr[reg] = value;
        written_register_ = reg;
    }
}

void IopInterpreter::step(IopState& state) {
    if (!watched_.empty() && watched(state.pc)) {
        watch_hook_(state);
    }

    const u32 address = state.pc;
    const bool in_delay_slot = std::exchange(state.in_delay_slot, false);

    if (interrupt_pending(state)) {
        // A load in flight still lands, or the handler would save the stale register.
        if (state.pending_load_register != 0) {
            state.gpr[std::exchange(state.pending_load_register, 0)] = state.pending_load_value;
        }
        take_exception(state, exception_interrupt, address, in_delay_slot);
        return;
    }

    // The instruction after a load still sees the old value, unless it replaces it.
    arriving_register_ = std::exchange(state.pending_load_register, 0);
    arriving_value_ = state.pending_load_value;
    written_register_ = 0;

    try {
        const u32 raw = load<u32>(state, address);
        timing_.begin(address, registers_read(raw));

        state.pc = state.next_pc;
        state.next_pc += 4;

        execute(state, raw, address);
    } catch (const GuestException& guest) {
        take_exception(state, guest.code, address, in_delay_slot);
    }
    const u32 waits = timing_.finish();
    if (timed_) {
        charge(waits);
    }

    if (arriving_register_ != 0 && arriving_register_ != written_register_) {
        state.gpr[arriving_register_] = arriving_value_;
    }
}

template <class T> T IopInterpreter::load(IopState& state, u32 address) {
    if (address % sizeof(T) != 0) {
        state.cop0[iop_cop0::bad_vaddr] = address;
        raise(exception_address_load);
    }
    if (address >= kseg2_start) {
        return T{};
    }
    return bus_.read<T>(address & physical_mask);
}

template <class T> void IopInterpreter::store(IopState& state, u32 address, T value) {
    if (address % sizeof(T) != 0) {
        state.cop0[iop_cop0::bad_vaddr] = address;
        raise(exception_address_store);
    }

    // With the cache isolated, stores only reach the cache, whose data isn't modelled.
    if (address >= kseg2_start ||
        (state.cop0[iop_cop0::status] & iop_cop0::status_isolate_cache) != 0) {
        return;
    }
    timing_.store(address);
    bus_.write<T>(address & physical_mask, value);
}

u32 IopInterpreter::load_merge_base(const IopState& state, u32 reg) const {
    return reg == arriving_register_ && reg != 0 ? arriving_value_ : state.gpr[reg];
}

void IopInterpreter::execute(IopState& state, u32 raw, u32 address) {
    const u32 opcode = bits(raw, 31, 26);
    const u32 rs = bits(raw, 25, 21);
    const u32 rt = bits(raw, 20, 16);
    const u32 rd = bits(raw, 15, 11);
    const u32 sa = bits(raw, 10, 6);
    const u32 immediate = bits(raw, 15, 0);
    const u32 extended = sign_extend_16(immediate);

    const u32 s = state.gpr[rs];
    const u32 t = state.gpr[rt];
    const auto signed_s = static_cast<s32>(s);
    const auto signed_t = static_cast<s32>(t);

    const u32 effective = s + extended;

    const auto branch = [&](bool taken) {
        state.in_delay_slot = true;
        if (taken) {
            state.next_pc = state.pc + (extended << 2);
        }
    };
    const auto jump = [&](u32 target) {
        state.next_pc = target;
        state.in_delay_slot = true;
    };
    const auto add_checked = [&](s32 a, s32 b) {
        s32 sum;
        if (__builtin_add_overflow(a, b, &sum)) {
            raise(exception_overflow);
        }
        return static_cast<u32>(sum);
    };
    const auto defer = [&](u32 value) {
        if (rt != 0) {
            state.pending_load_register = rt;
            state.pending_load_value = value;
            if (arriving_register_ == rt) {
                arriving_register_ = 0;
            }
        }
    };

    switch (opcode) {
    case 0x00:
        switch (bits(raw, 5, 0)) {
        case 0x00: write_register(state, rd, t << sa); break;
        case 0x02: write_register(state, rd, t >> sa); break;
        case 0x03: write_register(state, rd, static_cast<u32>(signed_t >> sa)); break;
        case 0x04: write_register(state, rd, t << (s & 31)); break;
        case 0x06: write_register(state, rd, t >> (s & 31)); break;
        case 0x07: write_register(state, rd, static_cast<u32>(signed_t >> (s & 31))); break;
        case 0x08:
        case 0x09:
            // For the census (common/usage.h): a jump from memory into the ROM is the IOP given
            // back to the ROM's code by software, and where to says for what: its first
            // instruction is the reset's.
            if ((s & 0x1FFF'FFFF) >= 0x1FC0'0000 && (address & 0x1FFF'FFFF) < 0x1FC0'0000)
                [[unlikely]] {
                usage::note(usage::before_program() ? "bios.before.into-rom" : "bios.into-rom", s,
                            [&] { return std::format("{:08x}", s); });
            }
            jump(s);
            if (bits(raw, 5, 0) == 0x09) {
                write_register(state, rd, address + 8);
            }
            break;
        case 0x0C: raise(exception_syscall);
        case 0x0D: raise(exception_break);
        case 0x10:
            timing_.read_hilo();
            write_register(state, rd, state.hi);
            break;
        case 0x11:
            timing_.write_hilo();
            state.hi = s;
            break;
        case 0x12:
            timing_.read_hilo();
            write_register(state, rd, state.lo);
            break;
        case 0x13:
            timing_.write_hilo();
            state.lo = s;
            break;
        case 0x18: {
            timing_.multiply(s, true);
            const s64 product = s64{signed_s} * s64{signed_t};
            state.lo = static_cast<u32>(product);
            state.hi = static_cast<u32>(static_cast<u64>(product) >> 32);
            break;
        }
        case 0x19: {
            timing_.multiply(s, false);
            const u64 product = u64{s} * u64{t};
            state.lo = static_cast<u32>(product);
            state.hi = static_cast<u32>(product >> 32);
            break;
        }
        case 0x1A:
            timing_.divide();
            if (t == 0) {
                state.lo = signed_s >= 0 ? 0xFFFFFFFF : 1;
                state.hi = s;
            } else if (s == 0x80000000 && t == 0xFFFFFFFF) {
                state.lo = s;
                state.hi = 0;
            } else {
                state.lo = static_cast<u32>(signed_s / signed_t);
                state.hi = static_cast<u32>(signed_s % signed_t);
            }
            break;
        case 0x1B:
            timing_.divide();
            state.lo = t == 0 ? 0xFFFFFFFF : s / t;
            state.hi = t == 0 ? s : s % t;
            break;
        case 0x20: write_register(state, rd, add_checked(signed_s, signed_t)); break;
        case 0x21: write_register(state, rd, s + t); break;
        case 0x22: {
            s32 difference;
            if (__builtin_sub_overflow(signed_s, signed_t, &difference)) {
                raise(exception_overflow);
            }
            write_register(state, rd, static_cast<u32>(difference));
            break;
        }
        case 0x23: write_register(state, rd, s - t); break;
        case 0x24: write_register(state, rd, s & t); break;
        case 0x25: write_register(state, rd, s | t); break;
        case 0x26: write_register(state, rd, s ^ t); break;
        case 0x27: write_register(state, rd, ~(s | t)); break;
        case 0x2A: write_register(state, rd, signed_s < signed_t ? 1 : 0); break;
        case 0x2B: write_register(state, rd, s < t ? 1 : 0); break;
        default: raise(exception_reserved);
        }
        break;

    case 0x01: {
        const bool taken = bit(raw, 16) ? signed_s >= 0 : signed_s < 0;
        branch(taken);
        if (bits(raw, 20, 17) == 0x8) {
            write_register(state, 31, address + 8);
        }
        break;
    }
    case 0x02:
        jump((state.pc & 0xF0000000) | (bits(raw, 25, 0) << 2));
        skip_idle_loop(state, address);
        break;
    case 0x03:
        jump((state.pc & 0xF0000000) | (bits(raw, 25, 0) << 2));
        write_register(state, 31, address + 8);
        break;
    case 0x04: branch(s == t); break;
    case 0x05: branch(s != t); break;
    case 0x06: branch(signed_s <= 0); break;
    case 0x07: branch(signed_s > 0); break;
    case 0x08: write_register(state, rt, add_checked(signed_s, static_cast<s32>(extended))); break;
    case 0x09:
        // `li $0, n` does nothing, so linkers use it to number an import in its stub's delay slot.
        if (rt == 0 && rs == 0 && (import_hook_ || usage::enabled())) {
            run_import_hook(state, address, immediate);
            break;
        }
        write_register(state, rt, s + extended);
        break;
    case 0x0A: write_register(state, rt, signed_s < static_cast<s32>(extended) ? 1 : 0); break;
    case 0x0B: write_register(state, rt, s < extended ? 1 : 0); break;
    case 0x0C: write_register(state, rt, s & immediate); break;
    case 0x0D: write_register(state, rt, s | immediate); break;
    case 0x0E: write_register(state, rt, s ^ immediate); break;
    case 0x0F: write_register(state, rt, immediate << 16); break;

    case 0x10:
        switch (rs) {
        case 0x00: defer(state.cop0[rd]); break;
        case 0x04:
            if (rd == iop_cop0::cause) {
                state.cop0[rd] = (state.cop0[rd] & ~0x300u) | (t & 0x300);
            } else if (rd != iop_cop0::prid) {
                state.cop0[rd] = t;
            }
            break;
        case 0x10:
            if (bits(raw, 5, 0) == 0x10) { // RFE
                u32& status = state.cop0[iop_cop0::status];
                status = (status & ~0xFu) | ((status >> 2) & 0xF);
                break;
            }
            raise(exception_reserved);
        default: raise(exception_reserved);
        }
        break;

    case 0x20:
        timing_.load(effective, rt);
        defer(static_cast<u32>(s32{static_cast<s8>(load<u8>(state, effective))}));
        break;
    case 0x21:
        timing_.load(effective, rt);
        defer(static_cast<u32>(s32{static_cast<s16>(load<u16>(state, effective))}));
        break;
    case 0x23:
        timing_.load(effective, rt);
        defer(load<u32>(state, effective));
        break;
    case 0x24:
        timing_.load(effective, rt);
        defer(load<u8>(state, effective));
        break;
    case 0x25:
        timing_.load(effective, rt);
        defer(load<u16>(state, effective));
        break;

    case 0x22: { // LWL
        timing_.load(effective, rt);
        const u32 shift = (effective & 3) * 8;
        const u32 memory = load<u32>(state, effective & ~3u);
        defer((memory << (24 - shift)) | (load_merge_base(state, rt) & (0x00FFFFFFu >> shift)));
        break;
    }
    case 0x26: { // LWR
        timing_.load(effective, rt);
        const u32 shift = (effective & 3) * 8;
        const u32 memory = load<u32>(state, effective & ~3u);
        const u32 kept = load_merge_base(state, rt) & ~(~u32{0} >> shift);
        defer((memory >> shift) | kept);
        break;
    }

    case 0x28: store<u8>(state, effective, static_cast<u8>(t)); break;
    case 0x29: store<u16>(state, effective, static_cast<u16>(t)); break;
    case 0x2B: store<u32>(state, effective, t); break;

    case 0x2A: { // SWL
        const u32 shift = (effective & 3) * 8;
        const u32 aligned = effective & ~3u;
        const u32 mask = ~u32{0} >> (24 - shift);
        store<u32>(state, aligned, (t >> (24 - shift)) | (load<u32>(state, aligned) & ~mask));
        break;
    }
    case 0x2E: { // SWR
        const u32 shift = (effective & 3) * 8;
        const u32 aligned = effective & ~3u;
        const u32 mask = ~u32{0} << shift;
        store<u32>(state, aligned, (t << shift) | (load<u32>(state, aligned) & ~mask));
        break;
    }

    default: raise(exception_reserved);
    }
}

Iop::Iop(Scheduler& scheduler, Bus& bus)
    : Process{scheduler, "iop", ticks_per_iop_cycle}, interpreter_{bus} {}

void Iop::main() {
    for (;;) {
        const u64 spent = interpreter_.run(state_, cycles_until_limit());
        if (interpreter_.ended_idle()) {
            // From where it really got to, as the EE does.
            wait_idle(spent - interpreter_.skipped_cycles());
        } else {
            wait_parked(spent);
        }
    }
}

void Iop::set_interrupt_line(bool asserted) {
    u32& cause = state_.cop0[iop_cop0::cause];
    cause = asserted ? cause | iop_cop0::cause_hardware_interrupt
                     : cause & ~iop_cop0::cause_hardware_interrupt;
}

void Iop::catch_up() {
    wait(interpreter_.take_elapsed_cycles());
}

// As Ee::limit_lowered(): an event the IOP scheduled without a device access around it.
void Iop::limit_lowered() {
    const u64 until = cycles_until_limit();
    const u64 elapsed = interpreter_.elapsed_cycles();
    interpreter_.set_remaining_cycles(until > elapsed ? until - elapsed : 0);
}

void Iop::update_budget() {
    interpreter_.set_remaining_cycles(cycles_until_limit());
}
