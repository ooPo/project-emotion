#pragma once

// A measuring instrument, not part of the emulator's timing: what the EE's caches, dual issue and
// latencies would cost, as docs/ee-hardware.md measured them, for the instructions the
// interpreter runs. Store misses fill their line and wait as load misses do, and a miss that
// replaces a dirty line waits longer, as ee-timing's store tests measured. Set PS2EMU_EE_MODEL to a file to have a summary written there at exit, and
// PS2EMU_EE_MODEL_COUNTS to a file to log the model's cycles at every read of Count.

#include "common/types.h"

#include <array>
#include <cstdio>
#include <cstdlib>

namespace ee_cost_model {

struct Parameters {
    u32 load_miss = 37;      // A data cache miss in RDRAM's open page
    u32 page_miss = 15;      // More when it isn't
    u32 write_back = 18;     // More when the line it replaces is dirty
    u32 store_miss = 22;     // A store's, before that: 40 in all, with a write-back, measured
    u32 fetch_miss = 41;     // An instruction cache line
    u32 taken_branch = 1;    // A bubble after a jump away from the next instruction
    u32 register_jump = 2;   // After JR or JALR instead
    u32 sync_p = 4;          // SYNC.P's own wait, beyond its issue
    u32 uncached_store = 5;  // Beyond its issue, once the write buffer is full
    u32 accelerated_store_line = 9;
};

enum class Class : u8 { Alu, Memory, Branch, MulDiv, Fpu, Cop2, System };

struct Decoded {
    Class kind = Class::Alu;
    std::array<u8, 3> sources{}; // Register numbers: 0-31 GPRs, 32-63 FPRs, 64 ACC; 0 is none
    u8 destination = 0;
    u8 latency = 1;
    u8 hilo_latency = 0; // When it writes HI and LO, how long until they're ready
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
    switch (op) {
    case 0x00:
        switch (funct) {
        case 0x08: set(Class::Branch, 0, 1, rs); d.register_jump = true; break;
        case 0x09: set(Class::Branch, rd, 1, rs); d.register_jump = true; break;
        case 0x0C: case 0x0D: set(Class::System, 0, 1); break;
        case 0x0F: set(Class::System, 0, 1); d.sync_p = (raw & 0x400) != 0; break;
        case 0x10: case 0x12: set(Class::MulDiv, rd, 1, hilo); break;
        case 0x11: case 0x13: set(Class::MulDiv, hilo, 1, rs); break;
        case 0x18: case 0x19: set(Class::MulDiv, rd, 4, rs, rt); d.hilo_latency = 4; break;
        case 0x1A: case 0x1B: set(Class::MulDiv, 0, 1, rs, rt); d.hilo_latency = 37; break;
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
            set(Class::MulDiv, rd, 4, rs, rt, hilo);
            d.hilo_latency = 4;
            break;
        case 0x1A: case 0x1B: set(Class::MulDiv, 0, 1, rs, rt); d.hilo_latency = 37; break;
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
    case 0x10: set(Class::System, 0, 1); break;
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
    if (d.destination == 0) {
        d.latency = 1;
    }
    return d;
}

// A set-associative cache of 64-byte lines, two ways, least recently used.
template <u32 Sets> struct Cache {
    std::array<std::array<u32, 2>, Sets> tags{};
    std::array<std::array<bool, 2>, Sets> valid{}, dirty{};
    std::array<u8, Sets> older{};

    // A CACHE instruction's index operation, on the way the address's bit 0 picks, or its hit
    // operation, on the line holding the address. Returns whether a dirty line was written back.
    bool invalidate(u32 address, bool by_index, bool write_back) {
        const u32 line = address >> 6;
        const u32 set = line % Sets;
        for (u32 way = 0; way < 2; ++way) {
            const bool chosen = by_index ? way == (address & 1)
                                         : valid[set][way] && tags[set][way] == line / Sets;
            if (chosen) {
                const bool wrote = write_back && valid[set][way] && dirty[set][way];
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

enum class Kind : u8 { Cached, Scratchpad, Uncached, Accelerated, Other };

struct Access {
    u32 address;
    bool store;
    Kind kind;
};

struct Model {
    Parameters p;
    Cache<128> icache;
    Cache<64> dcache;
    std::array<u64, 66> ready{}; // When each register's value is ready: GPRs, FPRs, ACC, HI/LO
    u64 cycle = 0;               // The cycle the last instruction issued in
    bool can_pair = false;       // Whether that cycle has room for one more
    Class last_kind = Class::System;
    u32 last_pc = 0;
    u32 open_page = 0xFFFFFFFF;
    u32 accelerated_line = 0xFFFFFFFF;
    bool last_register_jump = false;
    std::array<Access, 4> accesses{};
    u32 access_count = 0;
    u64 first_cycle = 0, last_cycle = 0;

    // Counts.
    u64 instructions = 0, paired = 0, dependency_stalls = 0, fetch_misses = 0, uncached_fetches = 0,
        load_misses = 0, store_misses = 0, page_misses = 0, write_backs = 0, waits = 0,
        taken = 0, store_miss_cycles = 0, uncached_stores = 0, memory_accesses = 0, scratchpad_accesses = 0,
        cached_accesses = 0;

    // A CACHE instruction: `op` is its rt field, `address` its effective address. Its write-back
    // waits as a miss's does.
    void cache_op(u32 op, u32 address) {
        switch (op) {
        case 0x07: icache.invalidate(address, true, false); break;  // IXIN
        case 0x0B: icache.invalidate(address, false, false); break; // IHIN
        case 0x14: case 0x16: case 0x18: case 0x1A: case 0x1C: {
            const bool by_index = op == 0x14 || op == 0x16;
            const bool write_back = op == 0x14 || op == 0x18 || op == 0x1C;
            if (dcache.invalidate(address, by_index, write_back)) {
                ++write_backs;
                cycle += p.write_back;
                can_pair = false;
            }
            break;
        }
        default: break;
        }
    }

    void data(const Access& a) {
        if (access_count < accesses.size()) {
            accesses[access_count++] = a;
        }
    }

    // One instruction, after it ran: its address, whether its fetch was cached, and the
    // emulator's own waits for it (registers, uncached memory, HI and LO).
    void instruction(u32 pc, u32 raw, bool fetch_cached, u32 emulator_wait, u64 emulator_cycle) {
        const Decoded d = decode(raw);
        if (instructions++ == 0) {
            first_cycle = emulator_cycle;
        }
        last_cycle = emulator_cycle;

        u64 earliest = 0;
        for (const u8 source : d.sources) {
            if (source != 0 && ready[source] > earliest) {
                earliest = ready[source];
            }
        }

        const bool sequential = pc == last_pc + 4;
        u64 issue;
        const bool pairable = can_pair && sequential && d.kind != Class::System &&
                              last_kind != Class::System &&
                              (d.kind != last_kind || d.kind == Class::Alu);
        if (pairable && earliest <= cycle) {
            issue = cycle;
            can_pair = false;
            ++paired;
        } else {
            u64 next = cycle + 1;
            if (!sequential && instructions > 1) {
                next += last_register_jump ? p.register_jump : p.taken_branch;
                ++taken;
            }
            if (earliest > next) {
                dependency_stalls += earliest - next;
                next = earliest;
            }
            issue = next;
            can_pair = true;
        }

        // The fetch.
        bool wrote_back = false;
        if (!fetch_cached) {
            ++uncached_fetches;
        } else if ((pc & 63) == 0 || !sequential) {
            if (!icache.access(pc, false, wrote_back)) {
                ++fetch_misses;
                issue += p.fetch_miss;
                can_pair = false;
            }
        }

        // Its data, through the data cache unless it's uncached or in the scratchpad.
        u64 done = issue;
        for (u32 i = 0; i < access_count; ++i) {
            const Access& a = accesses[i];
            ++memory_accesses;
            if (a.kind == Kind::Scratchpad) {
                ++scratchpad_accesses;
                continue;
            }
            if (a.kind == Kind::Uncached && a.store) {
                done += p.uncached_store;
                ++uncached_stores;
                continue;
            }
            if (a.kind == Kind::Accelerated && a.store) {
                if ((a.address >> 6) != accelerated_line) {
                    accelerated_line = a.address >> 6;
                    done += p.accelerated_store_line;
                }
                continue;
            }
            if (a.kind != Kind::Cached) {
                continue;
            }
            ++cached_accesses;
            if (dcache.access(a.address, a.store, wrote_back)) {
                continue;
            }
            u32 penalty = p.load_miss;
            if ((a.address >> 12) != open_page) {
                penalty += p.page_miss;
                ++page_misses;
                open_page = a.address >> 12;
            }
            if (a.store) {
                penalty = penalty - p.load_miss + p.store_miss;
            }
            if (wrote_back) {
                ++write_backs;
                penalty += p.write_back;
            }
            // A store miss fills its line first, as a load's does (ee-timing's store-then-load).
            if (a.store) {
                ++store_misses;
                store_miss_cycles += penalty;
            } else {
                ++load_misses;
            }
            done += penalty;
        }
        access_count = 0;
        if (d.sync_p) {
            done += p.sync_p;
        }
        // The model times HI and LO itself, so the emulator's own wait for them is left out.
        if (emulator_wait != 0 && d.kind != Class::MulDiv) {
            waits += emulator_wait;
            done += emulator_wait;
        }
        if (done != issue) {
            can_pair = false; // A blocking wait holds the whole pipeline
        }
        cycle = done;
        if (d.destination != 0) {
            ready[d.destination] = done + d.latency;
        }
        if (d.hilo_latency != 0) {
            ready[65] = done + d.hilo_latency;
        }
        if (d.kind == Class::Branch) {
            last_register_jump = d.register_jump; // Kept through its delay slot
        }
        ready[0] = 0;
        last_kind = d.kind;
        last_pc = pc;
    }
};

inline Model* model() {
    static Model* instance = std::getenv("PS2EMU_EE_MODEL") ? new Model{} : nullptr;
    return instance;
}

inline std::FILE* counts_file() {
    static std::FILE* file = [] {
        const char* path = std::getenv("PS2EMU_EE_MODEL_COUNTS");
        return path ? std::fopen(path, "w") : nullptr;
    }();
    return file;
}

// Writes the summary, with the emulator's own cycles over the same span.
inline void report() {
    Model* m = model();
    if (m == nullptr) {
        return;
    }
    const u64 emulator_cycles_elapsed = m->last_cycle - m->first_cycle;
    std::FILE* out = std::fopen(std::getenv("PS2EMU_EE_MODEL"), "w");
    if (out == nullptr) {
        return;
    }
    const u64 emulator_busy = m->instructions + m->waits;
    std::fprintf(out,
                 "instructions %llu\npaired %llu\ntaken %llu\ndependency_stalls %llu\n"
                 "fetch_misses %llu\nuncached_fetches %llu\nmemory_accesses %llu\n"
                 "scratchpad_accesses %llu\ncached_accesses %llu\nload_misses %llu\n"
                 "store_misses %llu\nstore_miss_cycles %llu\npage_misses %llu\n"
                 "write_backs %llu\nemulator_waits %llu\nmodel_cycles %llu\n"
                 "emulator_busy_cycles %llu\nemulator_elapsed_cycles %llu\n",
                 (unsigned long long)m->instructions, (unsigned long long)m->paired,
                 (unsigned long long)m->taken, (unsigned long long)m->dependency_stalls,
                 (unsigned long long)m->fetch_misses, (unsigned long long)m->uncached_fetches,
                 (unsigned long long)m->memory_accesses,
                 (unsigned long long)m->scratchpad_accesses,
                 (unsigned long long)m->cached_accesses, (unsigned long long)m->load_misses,
                 (unsigned long long)m->store_misses, (unsigned long long)m->store_miss_cycles,
                 (unsigned long long)m->page_misses, (unsigned long long)m->write_backs,
                 (unsigned long long)m->waits, (unsigned long long)m->cycle,
                 (unsigned long long)emulator_busy, (unsigned long long)emulator_cycles_elapsed);
    std::fclose(out);
}

} // namespace ee_cost_model
