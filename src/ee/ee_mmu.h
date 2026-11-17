#pragma once

#include "common/types.h"
#include "ee/ee_state.h"

#include <expected>

enum class EeAccess { Fetch, Load, Store };

enum class EeMmuFault { AddressError, TlbRefill, TlbInvalid, TlbModified };

// How the caches treat an access, from its segment or its TLB entry's C field.
enum class EeCacheMode : u8 { Cached, Uncached, Accelerated };

struct EeTranslation {
    u32 address; // Physical, or an offset into the scratchpad
    bool scratchpad;
    EeCacheMode cache = EeCacheMode::Cached;
};

// Translates a virtual address through the four stages in the manual's Figure 5-8. `hint` is the
// index of the TLB entry to try first. It's checked like any other entry, so a stale hint only
// costs a search, and it can start at any value.
std::expected<EeTranslation, EeMmuFault> translate_ee(const EeState& state, u32 address,
                                                      EeAccess access, u32& hint);

// Records a failed translation in BadVAddr, and in Context and EntryHi for TLB faults.
void record_ee_mmu_fault(EeState& state, u32 address, EeMmuFault fault);

void read_ee_tlb(EeState& state);             // TLBR
void write_ee_tlb(EeState& state, u32 index); // TLBWI and TLBWR
void probe_ee_tlb(EeState& state);            // TLBP
