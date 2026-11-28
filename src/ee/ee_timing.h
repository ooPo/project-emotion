#pragma once

// The EE's timing beyond a cycle an instruction: its fetch, dual issue, units' latencies, two
// caches and bus, as scripts/ee-timing measured them on a PS2 (docs/hardware/ee-hardware.md). Both
// engines are to charge by these rules, so that they agree cycle for cycle; for now only the
// interpreter does, when asked to.
//
// The rules, for one instruction:
//  - It issues in the same cycle as the one before when the two can pair, its operands are ready
//    and it has been fetched, and costs nothing more. Otherwise it issues a cycle or more later.
//  - Fetch brings an aligned doubleword a cycle. After a taken branch whose delay slot is in the
//    next doubleword it loses a cycle, which only shows when issue keeps up with it.
//  - A fetch that starts a cache line, or follows a jump, looks in the instruction cache, and a
//    miss holds everything.
//  - Memory doesn't block: a miss, or a read of uncached memory or a register, keeps the bus busy
//    and makes the loaded value late, but later instructions issue until one needs that value or
//    the bus. A hit doesn't need the bus, so it goes ahead under a miss.
//  - MULT and MULT1 each take one every two cycles; HI and LO are on the scoreboard.
//  - A branch-likely that skips its delay slot costs three cycles more, as a wrong guess.
//  - Everything an instruction waits beyond its first cycle goes into EeState::stall, which the
//    engine spends before the next one, so a run still never passes its end. That puts the wait
//    after the instruction, where it does the same to time as before it.
//
// Not modelled: a SYNC.P in the doubleword before a branch target, which is fetched though it
// doesn't run, delays a loop by up to four cycles; and a chain of dependent ALU instructions in a
// loop that starts on a doubleword costs two cycles a pass more than this says.

#include "common/types.h"

#include <array>

namespace ee_timing {

inline constexpr u32 load_miss = 37;     // From a load missing the data cache to its value
inline constexpr u32 page_miss = 15;     // More when it leaves RDRAM's open page
inline constexpr u32 write_back = 18;    // More when the line it replaces is dirty
inline constexpr u32 store_miss = 22;    // The bus, for a store's miss before any write-back
inline constexpr u32 fetch_miss = 41;    // An instruction cache line
inline constexpr u32 sync_p = 4;         // SYNC.P's own wait, beyond its issue
inline constexpr u32 uncached_store = 6; // The bus, for a store to uncached memory
inline constexpr u32 accelerated_store_line = 9; // A store waits while the buffer goes out
inline constexpr u32 accelerated_line_fill = 28; // A load's value, when the buffer fetches a line
inline constexpr u32 multiplier_busy = 2;        // MULT to the next MULT on the same pipe
inline constexpr u32 likely_skipped = 3;         // A branch-likely that skips its slot
inline constexpr u32 load_latency = 2;           // A load that hits, or reads the scratchpad
inline constexpr u32 register_jump = 1; // More fetch after JR or JALR, whose target isn't known

enum class Class : u8 { Alu, Memory, Branch, MulDiv, Fpu, Cop2, System };

inline constexpr u8 hilo_register = 65; // HI and LO, on the scoreboard

// Registers on the scoreboard: 0-31 the GPRs, 32-63 the FPRs, 64 ACC, 65 HI and LO.
inline constexpr u32 scoreboard_size = 66;

struct Decoded {
    Class kind = Class::Alu;
    std::array<u8, 3> sources{}; // 0 is none
    u8 destination = 0;
    u8 latency = 1;
    u8 hilo_latency = 0; // When it writes HI and LO, how long until they're ready
    u8 multiplier = 0;   // 1 for MULT's pipe, 2 for MULT1's
    bool load = false;
    bool register_jump = false;
    bool sync_p = false;
};

inline Decoded decode(u32 raw) {
    const u32 op = raw >> 26, funct = raw & 63;
    const auto field = [raw](u32 shift) { return static_cast<u8>((raw >> shift) & 31); };
    const u8 rs = field(21), rt = field(16), rd = field(11), fd = field(6);
    const auto fpr = [](u32 r) { return static_cast<u8>(32 + r); };
    constexpr u8 acc = 64;
    constexpr u8 hilo = 65;
    Decoded d;
    const auto set = [&](Class k, u8 dest, u8 lat, u8 a = 0, u8 b = 0, u8 c = 0) {
        d.kind = k;
        d.destination = dest;
        d.latency = lat;
        d.sources = {a, b, c};
    };
    // clang-format off
    switch (op) {
    case 0x00:
        switch (funct) {
        case 0x08: set(Class::Branch, 0, 1, rs); d.register_jump = true; break;
        case 0x09: set(Class::Branch, rd, 1, rs); d.register_jump = true; break;
        case 0x0C: case 0x0D: set(Class::System, 0, 1); break;
        case 0x0F: set(Class::Memory, 0, 1); d.sync_p = (raw & 0x400) != 0; break; // SYNC
        case 0x10: case 0x12: set(Class::MulDiv, rd, 1, hilo); break;
        case 0x11: case 0x13: set(Class::MulDiv, hilo, 1, rs); break;
        case 0x18: case 0x19:
            set(Class::MulDiv, rd, 4, rs, rt);
            d.hilo_latency = 3; // MFLO three cycles on, though rd takes four
            d.multiplier = 1;
            break;
        case 0x1A: case 0x1B: set(Class::MulDiv, 0, 1, rs, rt, hilo); d.hilo_latency = 37; break;
        default: set(Class::Alu, rd, 1, rs, rt); break;
        }
        break;
    case 0x01: set(Class::Branch, (rt & 0x10) ? 31 : 0, 1, rs); break;
    case 0x02: set(Class::Branch, 0, 1); break;
    case 0x03: set(Class::Branch, 31, 1); break;
    case 0x04: case 0x05: case 0x14: case 0x15: set(Class::Branch, 0, 1, rs, rt); break;
    case 0x06: case 0x07: case 0x16: case 0x17: set(Class::Branch, 0, 1, rs); break;
    case 0x1C:
        switch (funct) {
        case 0x00: case 0x01: case 0x18: case 0x19: case 0x20: case 0x21:
            set(Class::MulDiv, rd, 4, rs, rt, funct >= 0x18 && funct <= 0x19 ? 0 : hilo);
            d.hilo_latency = 4;
            d.multiplier = funct <= 0x01 ? 1 : 2; // MADD's pipe, or MULT1's and MADD1's
            break;
        case 0x1A: case 0x1B: set(Class::MulDiv, 0, 1, rs, rt, hilo); d.hilo_latency = 37; break;
        default: set(Class::Alu, rd, 1, rs, rt); break;
        }
        break;
    case 0x1A: case 0x1B: case 0x22: case 0x26: // LDL, LDR, LWL, LWR also merge rt
        set(Class::Memory, rt, 2, rs, rt);
        d.load = true;
        break;
    case 0x1E: case 0x20: case 0x21: case 0x23: case 0x24: case 0x25: case 0x27: case 0x37:
        set(Class::Memory, rt, 2, rs);
        d.load = true;
        break;
    case 0x1F: case 0x28: case 0x29: case 0x2A: case 0x2B: case 0x2C: case 0x2D: case 0x2E:
    case 0x3F:
        set(Class::Memory, 0, 1, rs, rt);
        break;
    case 0x2F: set(Class::System, 0, 1); break; // CACHE
    case 0x31: set(Class::Memory, fpr(rt), 2, rs); d.load = true; break;
    case 0x39: set(Class::Memory, 0, 1, rs, fpr(rt)); break;
    case 0x36: set(Class::Memory, 0, 2, rs); d.load = true; break;
    case 0x3E: set(Class::Memory, 0, 1, rs); break;
    case 0x33: set(Class::Alu, 0, 1); break; // PREF
    case 0x10:
        if (rs == 0x00) {
            set(Class::Memory, rt, 1); // MFC0, which pairs as a load does
        } else if (rs == 0x04) {
            set(Class::Memory, 0, 1, rt); // MTC0
        } else if (rs == 0x08) {
            set(Class::Branch, 0, 1); // BC0
        } else {
            set(Class::System, 0, 1);
        }
        break;
    case 0x11:
        if (rs == 0x00 || rs == 0x02) {
            set(Class::Fpu, rt, 2, fpr(rd));
        } else if (rs == 0x04 || rs == 0x06) {
            set(Class::Fpu, rs == 0x04 ? fpr(rd) : 0, 2, rt);
        } else if (rs == 0x08) {
            set(Class::Branch, 0, 1);
        } else if (rs == 0x10) {
            switch (funct) {
            case 0x00: case 0x01: case 0x02: set(Class::Fpu, fpr(fd), 4, fpr(rd), fpr(rt)); break;
            case 0x03: set(Class::Fpu, fpr(fd), 7, fpr(rd), fpr(rt)); break;
            case 0x04: set(Class::Fpu, fpr(fd), 7, fpr(rt)); break;
            case 0x16: set(Class::Fpu, fpr(fd), 13, fpr(rd), fpr(rt)); break;
            case 0x18: case 0x19: case 0x1A: set(Class::Fpu, acc, 4, fpr(rd), fpr(rt)); break;
            case 0x1C: case 0x1D: set(Class::Fpu, fpr(fd), 4, fpr(rd), fpr(rt), acc); break;
            case 0x1E: case 0x1F: set(Class::Fpu, acc, 1, fpr(rd), fpr(rt), acc); break;
            case 0x24: set(Class::Fpu, fpr(fd), 4, fpr(rd)); break;
            default: set(Class::Fpu, fpr(fd), 1, fpr(rd), fpr(rt)); break;
            }
        } else if (rs == 0x14) {
            set(Class::Fpu, fpr(fd), 4, fpr(rd));
        } else {
            set(Class::Fpu, 0, 1);
        }
        break;
    case 0x12:
        if (rs == 0x01 || rs == 0x02) {
            set(Class::Cop2, rt, 1);
        } else if (rs == 0x05 || rs == 0x06) {
            set(Class::Cop2, 0, 1, rt);
        } else if (rs == 0x08) {
            set(Class::Branch, 0, 1);
        } else {
            set(Class::Cop2, 0, 1);
        }
        break;
    default: set(Class::Alu, rt, 1, rs); break;
    }
    // clang-format on
    if (d.destination == 0) {
        d.latency = 1;
    }
    return d;
}

// A set-associative cache of 64-byte lines, two ways, least recently used. It holds tags only:
// the data is always memory's, so it changes when things happen, never what they read.
template <u32 Sets> struct Cache {
    std::array<std::array<u32, 2>, Sets> tags{};
    std::array<std::array<bool, 2>, Sets> valid{}, dirty{};
    std::array<u8, Sets> older{};

    // A CACHE instruction's index operation, on the way the address's bit 0 picks, or its hit
    // operation, on the line holding the address. Returns whether a dirty line was written back.
    bool invalidate(u32 address, bool by_index, bool writes_back) {
        const u32 line = address >> 6;
        const u32 set = line % Sets;
        for (u32 way = 0; way < 2; ++way) {
            const bool chosen =
                by_index ? way == (address & 1) : valid[set][way] && tags[set][way] == line / Sets;
            if (chosen) {
                const bool wrote = writes_back && valid[set][way] && dirty[set][way];
                valid[set][way] = false;
                dirty[set][way] = false;
                return wrote;
            }
        }
        return false;
    }

    // Returns whether it hit; on a miss fills the line, and says whether a dirty one left.
    bool access(u32 address, bool store, bool& wrote_back) {
        const u32 line = address >> 6;
        const u32 set = line % Sets;
        const u32 tag = line / Sets;
        wrote_back = false;
        for (u32 way = 0; way < 2; ++way) {
            if (valid[set][way] && tags[set][way] == tag) {
                older[set] = static_cast<u8>(1 - way);
                dirty[set][way] = dirty[set][way] || store;
                return true;
            }
        }
        const u32 way = older[set];
        wrote_back = valid[set][way] && dirty[set][way];
        tags[set][way] = tag;
        valid[set][way] = true;
        dirty[set][way] = store;
        older[set] = static_cast<u8>(1 - way);
        return false;
    }
};

using InstructionCache = Cache<128>; // 16 KB
using DataCache = Cache<64>;         // 8 KB

// Where a load or store goes, as the timing sees it.
enum class Memory : u8 { Cached, Scratchpad, Uncached, Accelerated, Other };

// What issuing an instruction costs: its first cycle, unless it pairs with the one before, and
// what it waits beyond that.
struct Issue {
    u32 spent;
    u32 wait;
};

// How the program goes on after an instruction.
enum class Flow : u8 {
    Sequential,
    Branch,  // To the branch's delay slot
    Slot,    // From a delay slot: to the target, if State::taken
    Skipped, // Anywhere else: past a branch-likely's skipped slot, or after ERET
};

// The timing's state, which lives in EeState and goes into saved states. Times are in
// EeState::cycles.
struct State {
    InstructionCache icache;
    DataCache dcache;
    std::array<u64, scoreboard_size> ready{}; // When each register's value is ready
    std::array<u64, 2> multiplier_free{};     // When each MULT pipe takes another
    u64 bus_free = 0;                         // When the bus takes another access
    // The doubleword fetched last, by address over 8, and the first cycle its instructions can
    // issue in. A taken branch's target comes `target_at`, unless the target is in its slot's
    // doubleword, `slot_doubleword`, which came a cycle sooner.
    u32 fetched = 0xFFFFFFFF;
    u64 fetched_at = 0;
    u32 branch_doubleword = 0;
    u32 slot_doubleword = 0;
    u64 target_at = 0;
    bool redirected = false;
    bool taken = false;         // Whether the last branch was
    bool register_jump = false; // Whether it was JR or JALR
    // The running instruction: the cycle it issued in, how much of state.stall it had put there
    // by then, and when its load's value is ready, if memory said so.
    u64 issued_at = 0;
    u32 stall_at_issue = 0;
    u64 loaded_at = 0;
    u32 last_pc = 0;
    u32 open_page = 0xFFFFFFFF; // RDRAM's, by address over 4 KB
    // The line the last miss fills, by address over 64, and when it's in.
    u32 filling = 0xFFFFFFFF;
    u64 filled_at = 0;
    u32 accelerated_line = 0xFFFFFFFF; // The uncached-accelerated buffer's, for loads
    // The line the uncached-accelerated buffer gathers stores for, and which of its bytes they
    // have written.
    u32 store_line = 0xFFFFFFFF;
    u64 store_bytes = 0;
    Class last_kind = Class::System;
    bool can_pair = false; // Whether the last instruction's cycle has room for one more

    // Starts an access that needs the bus at `now` or once the bus is free, keeping it `busy`
    // cycles. Returns how long the instruction waits for it.
    u32 use_bus(u64 now, u32 busy, u64& start) {
        start = bus_free > now ? bus_free : now;
        bus_free = start + busy;
        return static_cast<u32>(start - now);
    }

    // A load or store of `bytes` at `now`, the running instruction's time so far. `wait` is what
    // the emulator measured a load from uncached memory or a register to wait beyond its cycle,
    // or 0. Returns how long the instruction waits; a load's value may come later still.
    u32 data(Memory memory, u32 address, bool store, u32 bytes, u32 wait, u64 now) {
        u64 start = now;
        switch (memory) {
        case Memory::Scratchpad: return 0;
        case Memory::Other:
            if (store || wait == 0) {
                return 0; // Writes to registers aren't measured; the BIOS's ROM is cached
            }
            {
                // A register: the bus for `wait` and its cycle, the value two cycles after that.
                const u32 waited = use_bus(now, wait + 1, start);
                loaded_at = start + wait + 1 + load_latency;
                return waited;
            }
        case Memory::Uncached:
            if (store) {
                return use_bus(now, uncached_store, start);
            } else {
                const u32 waited = use_bus(now, wait + 1, start);
                loaded_at = start + wait + load_latency;
                return waited;
            }
        case Memory::Accelerated: {
            if (!store) {
                if ((address >> 6) == accelerated_line) {
                    return 0;
                }
                accelerated_line = address >> 6;
                const u32 waited = use_bus(now, accelerated_line_fill, start);
                loaded_at = start + accelerated_line_fill;
                return waited;
            }
            // The buffer goes out to memory when a store needs another line, or bytes it holds
            // already: ee-timing's stores to the same 64 bytes each round wait each round.
            const u64 span = bytes >= 16 ? 0xFFFF : bytes >= 8 ? 0xFF : (u64{1} << bytes) - 1;
            const u64 covered = span << (address & 63);
            if ((address >> 6) != store_line || (store_bytes & covered) != 0) {
                store_line = address >> 6;
                store_bytes = covered;
                return use_bus(now, accelerated_store_line, start) + accelerated_store_line;
            }
            store_bytes |= covered;
            return 0;
        }
        case Memory::Cached: break;
        }
        bool wrote_back = false;
        if (dcache.access(address, store, wrote_back)) {
            if (!store && (address >> 6) == filling && filled_at > now) {
                loaded_at = filled_at; // A hit on the line still coming in waits for it
            }
            return 0;
        }
        u32 penalty = store ? store_miss : load_miss;
        if ((address >> 12) != open_page) {
            penalty += page_miss;
            open_page = address >> 12;
        }
        if (wrote_back) {
            penalty += write_back;
        }
        const u32 waited = use_bus(now, penalty, start);
        filling = address >> 6;
        filled_at = start + penalty;
        if (!store) {
            loaded_at = filled_at;
        }
        return waited;
    }

    // A CACHE instruction: `op` is its rt field, `address` its effective address. Returns what
    // it waits, for a write-back.
    u32 cache_op(u32 op, u32 address) {
        // clang-format off
        switch (op) {
        case 0x07: icache.invalidate(address, true, false); break;  // IXIN
        case 0x0B: icache.invalidate(address, false, false); break; // IHIN
        case 0x14: case 0x16: case 0x18: case 0x1A: case 0x1C: {
            const bool by_index = op == 0x14 || op == 0x16;
            const bool writes_back = op == 0x14 || op == 0x18 || op == 0x1C;
            if (dcache.invalidate(address, by_index, writes_back)) {
                return write_back;
            }
            break;
        }
        // clang-format on
        default: break;
        }
        return 0;
    }

    // Issues `d` from `address`, fetched from `physical` through the instruction cache if
    // `cached`, when the instruction before it issued in the cycle before `now`.
    Issue issue(const Decoded& d, u32 address, u64 now, u32 physical, bool cached) {
        // When it was fetched: with the doubleword before, or a cycle after it, or after a taken
        // branch, or as soon as it's wanted after anything else.
        const u32 doubleword = address >> 3;
        u64 fetch = now;
        if (redirected) {
            fetch = target_at - (doubleword == slot_doubleword ? 1 : 0);
            redirected = false;
        } else if (doubleword == fetched) {
            fetch = fetched_at;
        } else if (doubleword == fetched + 1) {
            fetch = fetched_at + 1;
        }

        u64 ready_at = fetch; // When its operands are ready, it's fetched, and its pipe is free
        for (const u8 source : d.sources) {
            ready_at = ready[source] > ready_at ? ready[source] : ready_at;
        }
        if (d.multiplier != 0 && multiplier_free[d.multiplier - 1] > ready_at) {
            ready_at = multiplier_free[d.multiplier - 1];
        }

        const bool sequential = address == last_pc + 4;
        u64 at = now;
        u32 spent = 1;
        if (can_pair && sequential && d.kind != Class::System && last_kind != Class::System &&
            (d.kind != last_kind || d.kind == Class::Alu) && ready_at < now) {
            at = now - 1;
            spent = 0;
            can_pair = false;
        } else {
            at = ready_at > now ? ready_at : now;
            can_pair = true;
        }

        // A fetch looks in the instruction cache when it starts a line, or follows a jump.
        if ((address & 63) == 0 || !sequential) {
            bool wrote_back = false;
            if (cached && !icache.access(physical, false, wrote_back)) {
                at += fetch_miss;
                fetch = at;
                can_pair = false;
            }
        }
        fetched = doubleword;
        fetched_at = fetch;

        if (d.multiplier != 0) {
            multiplier_free[d.multiplier - 1] = at + multiplier_busy;
        }
        issued_at = at;
        loaded_at = 0;
        last_pc = address;
        last_kind = d.kind;
        return {spent, static_cast<u32>(at - (now - 1 + spent))};
    }

    // Retires `d`, from `address`, once it has run, with `stall` holding what it has waited so
    // far, which this adds to.
    void retire(const Decoded& d, u32 address, u32& stall, Flow flow) {
        u64 done = issued_at + (stall - stall_at_issue); // After what memory held it for
        if (d.sync_p) {
            stall += sync_p;
            done += sync_p;
        }
        if (done != issued_at) {
            can_pair = false; // A wait holds the whole pipeline
        }
        if (d.destination != 0) {
            u64 at = done + d.latency;
            if (d.load) {
                at = done + load_latency > loaded_at ? done + load_latency : loaded_at;
            }
            ready[d.destination] = at;
        }
        if (d.hilo_latency != 0) {
            ready[65] = done + d.hilo_latency;
        }
        ready[0] = 0;

        const u32 doubleword = address >> 3;
        switch (flow) {
        case Flow::Sequential: break;
        case Flow::Branch:
            branch_doubleword = doubleword;
            register_jump = d.register_jump;
            break;
        case Flow::Slot:
            if (taken) {
                // The target is fetched a cycle after the slot, or two when the slot was in the
                // doubleword after the branch's, and one more after JR or JALR.
                redirected = true;
                slot_doubleword = doubleword;
                target_at = fetched_at + 1 + (doubleword != branch_doubleword ? 1 : 0) +
                            (register_jump ? ee_timing::register_jump : 0);
            }
            break;
        case Flow::Skipped:
            // A branch-likely that skipped its slot, as a wrong guess, or ERET.
            if (d.kind == Class::Branch) {
                stall += likely_skipped;
            }
            can_pair = false;
            fetched = 0xFFFFFFFF;
            break;
        }
    }

    // After an exception, the handler is fetched afresh.
    void exception() {
        can_pair = false;
        redirected = false;
        fetched = 0xFFFFFFFF;
    }
};

} // namespace ee_timing
