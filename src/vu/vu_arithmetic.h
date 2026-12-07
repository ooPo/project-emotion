#pragma once

#include "common/ps2_float.h"
#include "common/types.h"

#include <optional>

class VectorUnit;

// The register fields that floating-point vector instructions share, between macro instructions
// and microprograms.
struct VuFields {
    u32 dest;
    u32 ft;
    u32 fs;
    u32 fd;
    u32 broadcast; // The lane a broadcast instruction uses, or ITOF's and FTOI's fraction
};

using VuUpperFn = void (*)(VectorUnit& unit, const VuFields& fields);

// A floating-point vector instruction, decoded: what runs it, and its fields. `run` is null if
// it isn't one of these.
struct VuUpperOp {
    VuUpperFn run = nullptr;
    VuFields fields{};
};

// Whether float arithmetic rounds exactly as the PS2 does, in integer code, or uses the host's
// SIMD, which is several times faster and can differ in the last place. Fast arithmetic needs
// host_float::Ps2Rounding set around it. Choose before decoding anything: instructions decoded
// already keep the choice they were decoded with. Exact is the default.
void use_exact_vu_floats(bool exact);
bool exact_vu_floats();
// How the units' DIV, SQRT, RSQRT and the EFU settle a result's last place: as a console's
// divider does with exact floats, and cut without, which is the same or one less.
ps2_float::Divider vu_divider();

// For the realtime machine (docs/realtime-mode.md): OPMULA and OPMSUB done with the host's
// floats, as the rest of the arithmetic is without exact floats, where they're otherwise done
// exactly even then. For the whole process, as use_exact_vu_floats() is.
void use_fast_outer_products(bool fast);
bool fast_outer_products();

// For the realtime machine too: a VU1 program's compiled arithmetic makes its flags only where
// a flag test can read them (VuJit::compile_pairs()), so MAC and the status are right at every
// test, and the status's sticky bits gather only what was made. Without exact floats only.
void use_lazy_vu_flags(bool lazy);
bool lazy_vu_flags();

// What one of the four-lane arithmetic instructions does, for a JIT to compile it.
enum class VuOperation { Add, Subtract, Multiply, MultiplyAdd, MultiplySubtract };
enum class VuSecond { Register, Broadcast, I, Q };
struct VuArithmetic {
    VuOperation operation;
    VuSecond second;
    bool to_accumulator;
    VuFields fields;
};

// What `raw` does, if it's one of those.
std::optional<VuArithmetic> vu_arithmetic_of(u32 raw);

// Selected by the low 11 bits. A microprogram decodes each instruction once and keeps the result.
VuUpperOp decode_vu_upper(u32 raw);

// Decodes and runs one. Returns false if `raw` isn't one of these.
bool execute_vu_arithmetic(VectorUnit& unit, u32 raw);
