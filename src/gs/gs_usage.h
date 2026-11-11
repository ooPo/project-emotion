#pragma once

#include "common/types.h"
#include "gs/gs_renderer.h"

// The GS's part of the census (common/usage.h): the modes each primitive draws in, transfers and
// the privileged registers.
namespace gs_usage {

// `attributes` is PRIM or PRMODE, whichever applies.
void note_primitive(const GsPrimitive& primitive, u64 attributes, bool prmodecont);
void note_transfer(u32 direction, u64 bitbltbuf);
void note_privileged(u32 index, u64 value);

} // namespace gs_usage
