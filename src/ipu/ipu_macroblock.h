#pragma once

#include "common/types.h"
#include "ipu/ipu_bitstream.h"

#include <array>
#include <optional>
#include <span>

// What a block decode needs to know, from the command and IPU_CTRL.
struct IpuBlockSettings {
    bool intra = false;
    bool field_dct = false;
    bool table_one = false;
    bool alternate_scan = false;
    bool nonlinear_scale = false;
    bool mpeg1 = false;
    u32 quantiser_code = 0;
    u32 dc_precision = 0;
    std::span<const u8, 64> intra_matrix;
    std::span<const u8, 64> non_intra_matrix;
};

// The decoded macroblock: 16x16 luma, then 8x8 of each chroma plane.
inline constexpr u32 ipu_macroblock_samples = 384;
using IpuMacroblock = std::array<s16, ipu_macroblock_samples>;

// Each plane's DC value is coded as a difference from the last one.
using IpuDcPredictors = std::array<s32, 3>;

struct IpuDecoded {
    IpuMacroblock samples{};
    IpuDcPredictors predictors{};
    u32 coded_blocks = 0;
    u32 bits = 0;
    // The stream has an invalid code here, and `bits` stops at it. The samples decoded before it
    // that a PS2 sends anyway come first in `samples`.
    bool error = false;
    u32 samples_before_error = 0;
    // Which of the six blocks the error is in, or -1 for one in the macroblock's header.
    s32 error_block = -1;
    // How many times a block's coefficients ran on into the block after.
    u32 blocks_run_into = 0;
    // At least 8 zero bits follow, which is how a start code begins.
    bool start_code = false;
    // What the macroblock's header chose, for the next one in a slice.
    u32 quantiser_code = 0;
};

// Decodes one macroblock of an intra slice, for IDEC, with its header. A slice's first macroblock
// has no address increment.
std::optional<IpuDecoded> ipu_decode_slice_macroblock(const IpuBitstream& stream,
                                                      IpuBlockSettings settings,
                                                      const IpuDcPredictors& predictors, bool first,
                                                      bool decode_dct_type);

// Decodes one macroblock starting at the stream's position, without consuming anything. Returns
// nothing if the stream ends too soon, so that the caller can try again with more data.
std::optional<IpuDecoded> ipu_decode_macroblock(const IpuBitstream& stream,
                                                const IpuBlockSettings& settings,
                                                const IpuDcPredictors& predictors);
