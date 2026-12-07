#include "ee/ee_mmu.h"

#include "common/bits.h"

namespace {

constexpr u32 kuseg_end = 0x80000000;
constexpr u32 kseg0_end = 0xA0000000;
constexpr u32 kseg1_end = 0xC0000000;
constexpr u32 ksseg_end = 0xE0000000;
constexpr u32 unmapped_mask = 0x1FFFFFFF;

constexpr u32 vpn2_low_bits = 0x1FFF;
constexpr u32 scratchpad_offset_mask = scratchpad_size - 1;

constexpr u32 entry_lo_global = 1u << 0;
constexpr u32 entry_lo_valid = 1u << 1;
constexpr u32 entry_lo_dirty = 1u << 2;
constexpr u32 entry_lo_uncached = 2u << 3;
constexpr u32 entry_lo_cached = 3u << 3;
constexpr u32 entry_lo_accelerated = 7u << 3;
constexpr u32 entry_lo_cache_mask = 7u << 3;
constexpr u32 entry_lo0_scratchpad = 1u << 31;

constexpr u32 index_miss = 1u << 31;

constexpr unsigned ksu_high = 4;
constexpr unsigned ksu_low = 3;
constexpr u32 ksu_supervisor = 1;
constexpr u32 ksu_user = 2;

bool is_scratchpad(const EeTlbEntry& entry) {
    return (entry.entry_lo[0] & entry_lo0_scratchpad) != 0;
}

// A scratchpad entry spans 16 KB even though the manual requires its MASK to be zero.
bool entry_matches(const EeTlbEntry& entry, u32 address, u32 asid) {
    const u32 ignored =
        is_scratchpad(entry) ? scratchpad_offset_mask : entry.page_mask | vpn2_low_bits;
    return ((address ^ entry.vpn2) & ~ignored) == 0 && (entry.global || entry.asid == asid);
}

bool address_allowed(const EeState& state, u32 address) {
    const u32 status = state.cop0[cop0::status];
    if ((status & (cop0::status_exl | cop0::status_erl)) != 0) {
        return true;
    }

    const u32 ksu = bits(status, ksu_high, ksu_low);
    if (ksu == ksu_user) {
        return address < kuseg_end;
    }
    if (ksu == ksu_supervisor) {
        return address < kuseg_end || (address >= kseg1_end && address < ksseg_end);
    }
    return true;
}

} // namespace

std::expected<EeTranslation, EeMmuFault> translate_ee(const EeState& state, u32 address,
                                                      EeAccess access, u32& hint) {
    if (!address_allowed(state, address)) {
        return std::unexpected{EeMmuFault::AddressError};
    }

    if (address >= kuseg_end && address < kseg1_end) {
        return EeTranslation{address & unmapped_mask, false,
                             address < kseg0_end ? EeCacheMode::Cached : EeCacheMode::Uncached};
    }
    if (address < kuseg_end && (state.cop0[cop0::status] & cop0::status_erl) != 0) {
        return EeTranslation{address, false, EeCacheMode::Uncached};
    }

    const u32 asid = state.cop0[cop0::entry_hi] & 0xFF;

    if (hint >= state.tlb.size() || !entry_matches(state.tlb[hint], address, asid)) {
        hint = 0;
        while (hint < state.tlb.size() && !entry_matches(state.tlb[hint], address, asid)) {
            ++hint;
        }
        if (hint == state.tlb.size()) {
            return std::unexpected{EeMmuFault::TlbRefill};
        }
    }

    const EeTlbEntry& entry = state.tlb[hint];

    if (is_scratchpad(entry)) {
        if ((entry.entry_lo[0] & entry_lo_valid) == 0) {
            return std::unexpected{EeMmuFault::TlbInvalid};
        }
        if (access == EeAccess::Store && (entry.entry_lo[0] & entry_lo_dirty) == 0) {
            return std::unexpected{EeMmuFault::TlbModified};
        }
        return EeTranslation{address & scratchpad_offset_mask, true};
    }

    const u32 page_offset = (entry.page_mask >> 1) | 0xFFF;
    const bool odd_page = (address & (page_offset + 1)) != 0;
    const u32 entry_lo = entry.entry_lo[odd_page ? 1 : 0];

    if ((entry_lo & entry_lo_valid) == 0) {
        return std::unexpected{EeMmuFault::TlbInvalid};
    }
    if (access == EeAccess::Store && (entry_lo & entry_lo_dirty) == 0) {
        return std::unexpected{EeMmuFault::TlbModified};
    }

    const u32 frame = bits(entry_lo, 25, 6) << 12;
    const u32 cache = entry_lo & entry_lo_cache_mask;
    return EeTranslation{(frame & ~page_offset) | (address & page_offset), false,
                         cache == entry_lo_uncached      ? EeCacheMode::Uncached
                         : cache == entry_lo_accelerated ? EeCacheMode::Accelerated
                                                         : EeCacheMode::Cached};
}

void record_ee_mmu_fault(EeState& state, u32 address, EeMmuFault fault) {
    state.cop0[cop0::bad_vaddr] = address;

    if (fault == EeMmuFault::AddressError) {
        return;
    }

    constexpr u32 context_base_mask = 0xFF800000;

    u32& context = state.cop0[cop0::context];
    context = (context & context_base_mask) | ((address & ~vpn2_low_bits) >> 9);

    u32& entry_hi = state.cop0[cop0::entry_hi];
    entry_hi = (address & ~vpn2_low_bits) | (entry_hi & 0xFF);
}

void read_ee_tlb(EeState& state) {
    const EeTlbEntry& entry = state.tlb[(state.cop0[cop0::index] & 0x3F) % state.tlb.size()];
    const u32 global = entry.global ? entry_lo_global : 0;

    state.cop0[cop0::page_mask] = entry.page_mask;
    state.cop0[cop0::entry_hi] = (entry.vpn2 | entry.asid) & ~entry.page_mask;
    state.cop0[cop0::entry_lo0] = entry.entry_lo[0] | global;
    state.cop0[cop0::entry_lo1] = entry.entry_lo[1] | global;
}

void write_ee_tlb(EeState& state, u32 index) {
    const u32 page_mask = state.cop0[cop0::page_mask];
    const u32 entry_hi = state.cop0[cop0::entry_hi];
    const u32 entry_lo0 = state.cop0[cop0::entry_lo0];
    const u32 entry_lo1 = state.cop0[cop0::entry_lo1];

    EeTlbEntry& entry = state.tlb[(index & 0x3F) % state.tlb.size()];

    ++state.tlb_generation;
    entry.page_mask = page_mask;
    entry.vpn2 = entry_hi & ~vpn2_low_bits & ~page_mask;
    entry.asid = entry_hi & 0xFF;
    entry.global = (entry_lo0 & entry_lo1 & entry_lo_global) != 0;
    entry.entry_lo = {entry_lo0 & ~entry_lo_global, entry_lo1 & ~entry_lo_global};

    // The cache field holds three values: cached, uncached, and uncached-accelerated. A
    // console gives every other value back as uncached, and a scratchpad entry's as cached
    // whatever was written, where the manual says uncached (docs/hardware/ee-hardware.md).
    const bool to_scratchpad = is_scratchpad(entry);
    for (u32& lo : entry.entry_lo) {
        const u32 cache = lo & entry_lo_cache_mask;
        if (to_scratchpad) {
            lo = (lo & ~entry_lo_cache_mask) | entry_lo_cached;
        } else if (cache != entry_lo_cached && cache != entry_lo_accelerated) {
            lo = (lo & ~entry_lo_cache_mask) | entry_lo_uncached;
        }
    }
}

void probe_ee_tlb(EeState& state) {
    const u32 entry_hi = state.cop0[cop0::entry_hi];
    const u32 address = entry_hi & ~vpn2_low_bits;
    const u32 asid = entry_hi & 0xFF;

    state.cop0[cop0::index] = index_miss;

    for (u32 i = 0; i < state.tlb.size(); ++i) {
        if (entry_matches(state.tlb[i], address, asid)) {
            state.cop0[cop0::index] = i;
            return;
        }
    }
}
