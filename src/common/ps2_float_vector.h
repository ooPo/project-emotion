#pragma once

#include "common/ps2_float.h"
#include "common/types.h"

#include <array>

// The vector units do the same operation on four lanes at once, so these do too, giving exactly
// what ps2_float's single operations give lane by lane. On hosts with AVX2 they run as vector
// instructions; elsewhere they fall back to the single operations.
namespace ps2_float {

using Lanes = std::array<u32, 4>;

struct Results4 {
    Lanes value{};
    u32 underflow = 0; // Bit n for lane n
    u32 overflow = 0;
};

Results4 add4(const Lanes& a, const Lanes& b);
Results4 subtract4(const Lanes& a, const Lanes& b);
Results4 multiply4(const Lanes& a, const Lanes& b);

// The single operations, lane by lane, which the vector versions must match.
Results4 add4_scalar(const Lanes& a, const Lanes& b);
Results4 multiply4_scalar(const Lanes& a, const Lanes& b);

// Whether add4 and multiply4 use vector instructions on this host.
bool vector_lanes_available();

} // namespace ps2_float
