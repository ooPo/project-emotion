#pragma once

#include "common/types.h"
#include "ee/ee_decoder.h"
#include "ee/ee_state.h"

// Executes a COP1 instruction, other than the branches and memory accesses.
void execute_ee_fpu(EeState& state, EeOp op, EeInstruction in);
