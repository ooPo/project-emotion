#pragma once

#include "common/types.h"
#include "ee/ee_decoder.h"
#include "ee/ee_state.h"

// Executes a COP1 instruction, other than the branches and memory accesses.
void execute_ee_fpu(EeState& state, EeOp op, EeInstruction in);

// One FPU instruction, by itself: the JIT calls these directly, with the instruction's word, once
// it knows COP1 is usable. Nothing for instructions that aren't the FPU's.
using EeFpuFunction = void (*)(EeState& state, u32 raw);
EeFpuFunction ee_fpu_function(EeOp op);
