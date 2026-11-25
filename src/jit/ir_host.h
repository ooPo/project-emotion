#pragma once

#include "jit/ir_a64.h"
#include "jit/ir_runtime.h"
#include "jit/ir_x64.h"

#include <span>

// The back end and routines for the host this runs on.
namespace ir {

#if defined(__aarch64__)
using HostBackend = A64Backend;
inline Routines assemble_function_routines(std::span<u8> into) {
    return assemble_function_routines_a64(into);
}
#else
using HostBackend = X64Backend;
inline Routines assemble_function_routines(std::span<u8> into) {
    return assemble_function_routines_x64(into);
}
#endif

} // namespace ir
