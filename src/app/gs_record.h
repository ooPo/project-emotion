#pragma once

#include "common/types.h"

#include <string_view>

struct Ps2;

// Writes every GS register write to a file, as scripts/gs-frame's probe commands, until `frames`
// FINISH writes, which samples make once a frame. The same file then runs on a PS2 and through
// gs-replay, so whole frames can be compared with the hardware's. With no path, it does nothing.
void record_gs(Ps2& ps2, std::string_view path, u64 frames);
