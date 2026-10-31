#pragma once

#include "common/types.h"

class VectorUnit;

// Runs a floating-point vector instruction, selected by the low 11 bits and fields it shares
// between macro instructions and microprograms. Returns false if `raw` isn't one of these.
bool execute_vu_arithmetic(VectorUnit& unit, u32 raw);
