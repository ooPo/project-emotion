#pragma once

#include "common/types.h"

#include <span>
#include <string_view>

// MPEG-2's variable length codes, as bit strings. Spaces are only for reading.
struct IpuCoefficientCode {
    static constexpr s8 end_of_block = -1;
    static constexpr s8 escape = -2;

    std::string_view bits;
    s8 run;
    u8 level;
};

struct IpuDcSizeCode {
    std::string_view bits;
    u8 size;
};

struct IpuPatternCode {
    std::string_view bits;
    u8 pattern;
};

std::span<const IpuCoefficientCode> ipu_coefficient_codes(bool table_one);
std::span<const IpuDcSizeCode> ipu_dc_size_codes(bool chroma);
std::span<const IpuPatternCode> ipu_coded_block_pattern_codes();
