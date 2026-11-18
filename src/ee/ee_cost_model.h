#pragma once

// A measuring instrument, not part of the emulator's timing: what the EE's caches, dual issue and
// latencies would cost, as docs/ee-hardware.md measured them, for the instructions the
// interpreter runs. Store misses fill their line and wait as load misses do, and a miss that
// replaces a dirty line waits longer, as ee-timing's store tests measured. Set PS2EMU_EE_MODEL to a file to have a summary written there at exit, and
// PS2EMU_EE_MODEL_COUNTS to a file to log the model's cycles at every read of Count.

#include "common/types.h"
#include "ee/ee_timing.h"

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

using ee_timing::Class;
using ee_timing::Decoded;
using ee_timing::decode;
template <u32 Sets> using Cache = ee_timing::Cache<Sets>;

using Kind = ee_timing::Memory;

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
