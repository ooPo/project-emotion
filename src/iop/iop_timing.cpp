#include "iop/iop_timing.h"

#include <algorithm>

namespace {

constexpr u32 physical_mask = 0x1FFFFFFF;

bool through_kseg1(u32 address) {
    return address >> 29 == 5;
}
bool through_kseg2(u32 address) {
    return address >= 0xC0000000;
}

bool is_ram(u32 physical) {
    return physical < 0x00800000; // 2 MB, mirrored
}
bool is_rom(u32 physical) {
    return physical >= 0x1FC00000;
}
bool is_scratchpad(u32 physical) {
    return physical >= 0x1F800000 && physical < 0x1F800400;
}

// Main memory's measured waits.
constexpr u32 ram_load_wait = 6;      // Uncached, or the first word of a miss
constexpr u32 ram_fetch_wait = 5;     // Each instruction fetched through KSEG1
constexpr u32 instruction_miss = 4;   // A line of four instructions from main memory
constexpr u32 line_fill_busy = 10;    // From a miss until the bus can take another access
// The ROM's: a load through KSEG1 waits 33, and so does each fetch, with a cycle of its own: 33
// an instruction. Not measured: its lines when cached, taken as its first word and a cycle for
// each of the other three.
constexpr u32 rom_load_wait = 33;
constexpr u32 rom_fetch_wait = rom_load_wait - 1;
constexpr u32 rom_line = rom_load_wait + 3;

// A register read's wait, by where it is. Those not measured are taken to wait as the INTC's do.
u32 register_wait(u32 physical) {
    if (physical >= 0x1D000000 && physical < 0x1E000000) {
        return 7; // The SIF
    }
    if (physical >= 0x1F402000 && physical < 0x1F402100) {
        return 6; // The CDVD
    }
    if (physical >= 0x1F900000 && physical < 0x1FA00000) {
        return 37; // The SPU2
    }
    return 4; // The INTC, the DMAC, the timers, SIO2, and the rest
}

constexpr u32 store_drain = 2;
constexpr u32 slow_window = 3;

} // namespace

void IopTiming::begin(u32 address, u32 reads) {
    before_ = 0;
    after_ = 0;
    if (slow_window_ != 0) {
        if (((reads >> slow_register_) & 1) != 0) {
            before_ = 1; // The slow load's result is a cycle late
            slow_window_ = 0;
        } else {
            --slow_window_;
        }
    }

    if (through_kseg2(address)) {
        return;
    }
    const u32 physical = address & physical_mask;
    if (through_kseg1(address)) {
        before_ += is_rom(physical) ? rom_fetch_wait : ram_fetch_wait;
        return;
    }
    const u32 line = physical >> line_bits;
    u32& tag = instruction_tags_[line % instruction_lines];
    if (tag != line) {
        tag = line;
        before_ += is_rom(physical) ? rom_line : instruction_miss;
    }
}

void IopTiming::wait_for_bus() {
    const u64 at = cycle_ + before_;
    if (bus_free_ > at) {
        before_ += static_cast<u32>(bus_free_ - at);
    }
}

void IopTiming::slow(u32 wait, u32 busy, u32 destination) {
    bus_free_ = cycle_ + before_ + busy;
    after_ += wait - 1;
    slow_register_ = destination;
    slow_window_ = destination != 0 ? slow_window : 0;
}

void IopTiming::load(u32 address, u32 destination) {
    if (through_kseg2(address)) {
        return;
    }
    const u32 physical = address & physical_mask;
    if (is_scratchpad(physical)) {
        return;
    }
    wait_for_bus();
    if (!through_kseg1(address) && (is_ram(physical) || is_rom(physical))) {
        const u32 line = physical >> line_bits;
        u32& tag = data_tags_[line % data_lines];
        if (tag == line) {
            return;
        }
        tag = line;
        const u32 wait = is_ram(physical) ? ram_load_wait : rom_load_wait;
        slow(wait, wait + line_fill_busy - ram_load_wait, destination);
        return;
    }
    const u32 wait = is_ram(physical)   ? ram_load_wait
                     : is_rom(physical) ? rom_load_wait
                                        : register_wait(physical);
    slow(wait, wait + 1, destination);
}

// Not measured: stores to registers, taken to go through the buffer as main memory's do.
void IopTiming::store(u32 address) {
    if (through_kseg2(address) || is_scratchpad(address & physical_mask)) {
        return;
    }
    const u64 at = cycle_ + before_;
    while (stores_[0] != 0 && stores_[0] <= at) { // Gone already
        stores_ = {stores_[1], 0};
    }
    u64 go = at;
    if (stores_[1] != 0) { // Full: this one waits for the oldest to go
        go = stores_[0];
        before_ += static_cast<u32>(go - at);
        stores_ = {stores_[1], 0};
    }
    const u64 done = std::max(go, stores_[0]) + store_drain;
    stores_[stores_[0] != 0 ? 1 : 0] = done;
}

void IopTiming::multiply(u32 rs, bool is_signed) {
    const u32 size = is_signed ? (static_cast<s32>(rs) < 0 ? ~rs : rs) : rs;
    const u32 latency = size < 0x800 ? 7 : size < 0x100000 ? 10 : 14;
    hilo_ready_ = cycle_ + before_ + latency;
}

void IopTiming::divide() {
    hilo_ready_ = cycle_ + before_ + 37;
}

void IopTiming::read_hilo() {
    const u64 at = cycle_ + before_;
    if (hilo_ready_ > at) {
        before_ += static_cast<u32>(hilo_ready_ - at);
    }
}

void IopTiming::pass(u64 cycles) {
    cycle_ += cycles;
}

u32 IopTiming::finish() {
    const u32 extra = before_ + after_;
    cycle_ += 1 + extra;
    return extra;
}
