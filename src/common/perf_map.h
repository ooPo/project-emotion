#pragma once

#include <cstddef>

#include "common/types.h"

// Names a JIT's compiled code for `perf`, which reads /tmp/perf-<pid>.map: one line per block, its
// host address, size and a name such as "ee 0x00123450". Only with PS2EMU_PERF_MAP set, as the
// file grows with every block compiled; otherwise this does nothing. Safe from any thread.
void note_compiled_code(const void* code, std::size_t size, const char* unit, u32 guest_address);
