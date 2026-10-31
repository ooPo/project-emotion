#pragma once

#include "common/types.h"
#include "ee/ee_decoder.h"
#include "ee/ee_state.h"

// Multiply and divide results go to HI/LO, where pipeline 1 uses the upper halves. These are lanes
// 0 and 1 of each register.
void store_ee_product(EeState& state, u32 lane, u32 rd, u64 product);
void divide_ee_signed(EeState& state, u32 lane, s32 dividend, s32 divisor);
void divide_ee_unsigned(EeState& state, u32 lane, u32 dividend, u32 divisor);

// Executes one of the 128-bit multimedia instructions.
void execute_ee_mmi(EeState& state, EeOp op, EeInstruction in);
