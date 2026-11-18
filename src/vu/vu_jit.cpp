#include "vu/vu_jit.h"

#include "common/bits.h"
#include "ee/x64_emitter.h"
#include "vu/vector_unit.h"
#include "vu/vu_core.h"
#include "vu/vu_hazards.h"

#include <sys/mman.h>

#include <array>
#include <bit>
#include <cstddef>
#include <cstring>
#include <new>
#include <optional>
#include <type_traits>

namespace {

using x64::Emitter;
using x64::Reg;

constexpr std::size_t code_size = 16 * 1024 * 1024;
constexpr std::size_t largest_block_code = 64 * 1024;
constexpr u32 longest_block = 64; // Pairs

constexpr u32 pair_size = 8;
constexpr u32 upper_flag_load_i = 1u << 31;
constexpr u32 upper_flag_end = 1u << 30;
constexpr u32 upper_nop = 0x2FF;
constexpr u32 lower_nop = 0x8000033C;
constexpr u32 lower_group = 0x40;

static_assert(std::is_standard_layout_v<VuRegisters>);
constexpr auto q_offset = static_cast<s32>(offsetof(VuRegisters, q));
constexpr auto i_offset = static_cast<s32>(offsetof(VuRegisters, i));
constexpr auto p_offset = static_cast<s32>(offsetof(VuRegisters, p));
constexpr auto acc_offset = static_cast<s32>(offsetof(VuRegisters, acc));
constexpr auto mac_offset = static_cast<s32>(offsetof(VuRegisters, mac));
constexpr auto status_offset = static_cast<s32>(offsetof(VuRegisters, status));
constexpr auto clipping_offset = static_cast<s32>(offsetof(VuRegisters, clipping));
constexpr auto cycle_offset = static_cast<s32>(offsetof(VuRegisters, cycle));
constexpr auto history_offset = static_cast<s32>(offsetof(VuRegisters, flag_history));
static_assert(offsetof(VuRegisters::FlagSnapshot, mac) == 8 &&
              offsetof(VuRegisters::FlagSnapshot, status) == 12 &&
              offsetof(VuRegisters::FlagSnapshot, clipping) == 16);
constexpr s32 vf_offset(u32 reg) {
    return static_cast<s32>(offsetof(VuRegisters, vf) + reg * sizeof(VuVector));
}
constexpr s32 vf_ready_offset(u32 reg, u32 lane) {
    return static_cast<s32>(offsetof(VuRegisters, vf_ready) + (reg * 4 + lane) * sizeof(u64));
}
constexpr s32 vi_ready_offset(u32 reg) {
    return static_cast<s32>(offsetof(VuRegisters, vi_ready) + reg * sizeof(u64));
}
constexpr s32 vi_offset(u32 reg) {
    return static_cast<s32>(offsetof(VuRegisters, vi) + reg * sizeof(u16));
}

// What the compiled arithmetic reads, which R12 points at.
struct alignas(16) Constants {
    VuVector exponent;
    VuVector sign;
    VuVector largest;
    VuVector magnitude;
    VuVector zero;
    std::array<VuVector, 16> dest;    // The lanes each DEST selects
    std::array<VuVector, 4> scale_up; // 2^0, 2^4, 2^12 and 2^15, for FTOI
    std::array<VuVector, 4> scale_down; // Their inverses, for ITOF
    std::array<u8, 16> vu_lane_order; // A movemask's lanes, X lowest, in the VU's order
    // CLIP's six new flags, from the lanes above the limit, X lowest, and those below its
    // negative, three bits up.
    std::array<u8, 64> clip_flags;
};

constexpr Constants make_constants() {
    Constants c{};
    c.exponent = {0x7F800000, 0x7F800000, 0x7F800000, 0x7F800000};
    c.sign = {0x80000000, 0x80000000, 0x80000000, 0x80000000};
    c.largest = {0x7F7FFFFF, 0x7F7FFFFF, 0x7F7FFFFF, 0x7F7FFFFF};
    c.magnitude = {0x7FFFFFFF, 0x7FFFFFFF, 0x7FFFFFFF, 0x7FFFFFFF};
    for (u32 dest = 0; dest < 16; ++dest) {
        for (u32 lane = 0; lane < 4; ++lane) {
            c.dest[dest][lane] = ((dest >> (3 - lane)) & 1) != 0 ? 0xFFFFFFFF : 0;
        }
    }
    constexpr std::array<u32, 4> fractions = {0, 4, 12, 15};
    for (u32 i = 0; i < 4; ++i) {
        for (u32 lane = 0; lane < 4; ++lane) {
            c.scale_up[i][lane] = (127 + fractions[i]) << 23;
            c.scale_down[i][lane] = (127 - fractions[i]) << 23;
        }
    }
    for (u32 index = 0; index < 64; ++index) {
        u32 flags = 0;
        for (u32 lane = 0; lane < 3; ++lane) {
            flags |= ((index >> lane) & 1) << (lane * 2);
            flags |= ((index >> (lane + 3)) & 1) << (lane * 2 + 1);
        }
        c.clip_flags[index] = static_cast<u8>(flags);
    }
    for (u32 lanes = 0; lanes < 16; ++lanes) {
        c.vu_lane_order[lanes] = static_cast<u8>(((lanes & 1) << 3) | ((lanes & 2) << 1) |
                                                 ((lanes & 4) >> 1) | ((lanes & 8) >> 3));
    }
    return c;
}

const Constants constants = make_constants();

constexpr x64::Mem pool(std::size_t offset) {
    return {x64::r12, static_cast<s32>(offset)};
}

u32 word_at(std::span<const u8> code, u32 address) {
    u32 value;
    std::memcpy(&value, code.data() + (address & (code.size() - 1)), sizeof(value));
    return value;
}

// Whether the interpreter must run a pair, rather than a block: anything that changes the flow,
// waits, or ends the program.
bool ends_block(u32 lower, u32 upper) {
    if ((upper & upper_flag_end) != 0) {
        return true;
    }
    if ((upper & 0x7FF) != upper_nop && decode_vu_upper(upper).run == nullptr) {
        return true; // Unknown, which the interpreter warns about
    }
    if ((upper & upper_flag_load_i) != 0 || lower == lower_nop) {
        return false;
    }
    const u32 opcode = bits(lower, 31, 25);
    if (opcode >= 0x20 && opcode <= 0x2F) {
        return true; // Branches and jumps
    }
    // XGKICK may wait for PATH1.
    return opcode == lower_group && (lower & 0x7FF) == 0x6FC;
}

// Which lanes of each register, and of ACC, hold what the fast arithmetic itself left there in
// this block, as DEST: X is 8. In the PS2's host mode, which rounds toward zero and flushes
// denormals, arithmetic never makes an exponent of 255 or a denormal, so such a lane is in host
// form already, and needn't be converted again. VF0 always is.
struct HostForm {
    static constexpr u32 accumulator = 32;
    std::array<u8, 33> lanes{};

    HostForm() { forget(); }
    void forget() {
        lanes.fill(0);
        lanes[0] = 0xF;
    }
    bool has(u32 reg, u32 dest) const { return (lanes[reg] & dest) == dest; }
};

// The fast arithmetic, as vu_arithmetic.cpp's arithmetic_fast does it, instruction for
// instruction, so that both give the same bits.
class ArithmeticCompiler {
public:
    explicit ArithmeticCompiler(Emitter& emitter) : e_{emitter} {}

    // Records the lanes it writes in `host_form`, and converts only what isn't in host form.
    void compile(const VuArithmetic& op, HostForm& host_form) {
        using enum VuOperation;
        const VuFields& f = op.fields;
        const u32 dest = f.dest;

        // Lanes outside DEST reach neither the result nor the flags.
        load(x64::xmm0, vf_offset(f.fs));
        if (!host_form.has(f.fs, dest)) {
            to_host_input(x64::xmm0);
        }
        bool second_in_host_form = false;
        switch (op.second) {
        case VuSecond::Register:
            load(x64::xmm1, vf_offset(f.ft));
            second_in_host_form = host_form.has(f.ft, dest);
            break;
        case VuSecond::Broadcast:
            splat(x64::xmm1, vf_offset(f.ft) + static_cast<s32>(f.broadcast * 4));
            second_in_host_form = host_form.has(f.ft, 8u >> f.broadcast);
            break;
        case VuSecond::I: splat(x64::xmm1, i_offset); break;
        case VuSecond::Q: splat(x64::xmm1, q_offset); break;
        }
        if (!second_in_host_form) {
            to_host_input(x64::xmm1);
        }

        e_.mov32(x64::r8, 0); // Sticky flags from a multiply-add's product
        switch (op.operation) {
        case Add:
            could_underflow(x64::xmm0, x64::xmm1);
            sum(x64::xmm0, x64::xmm1);
            break;
        case Subtract:
            negate(x64::xmm3, x64::xmm1);
            e_.sse(Sse::movaps, x64::xmm1, x64::xmm3);
            could_underflow(x64::xmm0, x64::xmm1);
            sum(x64::xmm0, x64::xmm1);
            break;
        case Multiply:
            both_nonzero(x64::xmm0, x64::xmm1);
            e_.sse(Sse::movaps, x64::xmm3, x64::xmm0);
            e_.sse(Sse::mulps, x64::xmm3, x64::xmm1);
            break;
        case MultiplyAdd:
        case MultiplySubtract:
            // The product's flags reach only the sticky ones.
            both_nonzero(x64::xmm0, x64::xmm1);
            e_.sse(Sse::movaps, x64::xmm3, x64::xmm0);
            e_.sse(Sse::mulps, x64::xmm3, x64::xmm1);
            lane_flags(x64::xmm3, dest);
            any_flags(x64::r8);
            load(x64::xmm0, acc_offset);
            if (!host_form.has(HostForm::accumulator, dest)) {
                to_host_input(x64::xmm0);
            }
            if (op.operation == MultiplySubtract) {
                negate(x64::xmm1, x64::xmm3);
            } else {
                e_.sse(Sse::movaps, x64::xmm1, x64::xmm3);
            }
            could_underflow(x64::xmm0, x64::xmm1);
            sum(x64::xmm0, x64::xmm1);
            break;
        }

        // XMM3 holds the result, and XMM2 the lanes whose zero means an underflow. All four
        // lanes go straight in; fewer are blended with what was there.
        if (op.to_accumulator || f.fd != 0) {
            const s32 target = op.to_accumulator ? acc_offset : vf_offset(f.fd);
            if (dest == 0xF) {
                e_.movdqu({x64::rbx, target}, x64::xmm3);
            } else {
                load(x64::xmm4, target);
                e_.sse(Sse::movaps, x64::xmm5,
                       pool(offsetof(Constants, dest) + dest * sizeof(VuVector)));
                e_.sse(Sse::movaps, x64::xmm6, x64::xmm5);
                e_.sse(Sse::pandn, x64::xmm6, x64::xmm4);
                e_.sse(Sse::pand, x64::xmm5, x64::xmm3);
                e_.sse(Sse::por, x64::xmm5, x64::xmm6);
                e_.movdqu({x64::rbx, target}, x64::xmm5);
            }
            host_form.lanes[op.to_accumulator ? HostForm::accumulator : f.fd] |=
                static_cast<u8>(dest);
        }
        lane_flags(x64::xmm3, dest);
        store_flags();
    }

    // The other upper instructions VU1 spends its time on, as the interpreter does them, with
    // fast floats: MAX and MINI, FTOI and ITOF, and CLIP. Returns false for anything else.
    bool compile_other(u32 raw) {
        const u32 dest = bits(raw, 24, 21);
        const u32 ft = bits(raw, 20, 16);
        const u32 fs = bits(raw, 15, 11);
        const u32 fd = bits(raw, 10, 6);
        const u32 low = raw & 3;
        const u32 funct = raw & 0x3F;
        if (funct >= 0x3C) {
            const u32 code = raw & 0x7FF;
            if ((code & ~3u) == 0x13C) {
                integer_to_float(ft, fs, dest, low);
                return true;
            }
            if ((code & ~3u) == 0x17C) {
                float_to_integer(ft, fs, dest, low);
                return true;
            }
            if (code == 0x1FF) {
                clip(ft, fs);
                return true;
            }
            return false;
        }
        if ((funct & ~3u) == 0x10 || (funct & ~3u) == 0x14) {
            load(x64::xmm1, vf_offset(ft));
            e_.pshufd(x64::xmm1, x64::xmm1, static_cast<u8>(low * 0x55));
            maximum(fd, fs, dest, (funct & ~3u) == 0x10);
            return true;
        }
        if (funct == 0x1D || funct == 0x1F) {
            splat(x64::xmm1, i_offset);
            maximum(fd, fs, dest, funct == 0x1D);
            return true;
        }
        if (funct == 0x2B || funct == 0x2F) {
            load(x64::xmm1, vf_offset(ft));
            maximum(fd, fs, dest, funct == 0x2B);
            return true;
        }
        return false;
    }

private:
    using Sse = x64::Sse;
    using Xmm = x64::Xmm;

    // `target`'s lanes in DEST become XMM3, unless it's VF0.
    void write_lanes(u32 target, u32 dest) {
        if (target == 0) {
            return;
        }
        load(x64::xmm4, vf_offset(target));
        e_.sse(Sse::movaps, x64::xmm5, pool(offsetof(Constants, dest) + dest * sizeof(VuVector)));
        e_.sse(Sse::movaps, x64::xmm6, x64::xmm5);
        e_.sse(Sse::pandn, x64::xmm6, x64::xmm4);
        e_.sse(Sse::pand, x64::xmm5, x64::xmm3);
        e_.sse(Sse::por, x64::xmm5, x64::xmm6);
        e_.movdqu({x64::rbx, vf_offset(target)}, x64::xmm5);
    }

    // `dst` = keys that order `src` as ps2_float::ordered_less() does: the bits, with a negative
    // one's magnitude inverted, compared as signed.
    void ordered_key(Xmm dst, Xmm src) {
        e_.sse(Sse::movaps, dst, src);
        e_.psrad(dst, 31);
        e_.sse(Sse::pand, dst, pool(offsetof(Constants, magnitude)));
        e_.sse(Sse::pxor, dst, src);
    }

    // MAX or MINI of VF[fs] and XMM1, into VF[fd].
    void maximum(u32 fd, u32 fs, u32 dest, bool want_larger) {
        load(x64::xmm0, vf_offset(fs));
        ordered_key(x64::xmm2, x64::xmm0);
        ordered_key(x64::xmm3, x64::xmm1);
        e_.sse(Sse::pcmpgtd, x64::xmm3, x64::xmm2); // Where VF[fs] is the smaller
        if (!want_larger) {
            e_.sse(Sse::movaps, x64::xmm2, x64::xmm0);
            e_.sse(Sse::movaps, x64::xmm0, x64::xmm1);
            e_.sse(Sse::movaps, x64::xmm1, x64::xmm2);
        }
        // XMM3 = XMM1 where the mask is set, and XMM0 elsewhere.
        e_.sse(Sse::pand, x64::xmm1, x64::xmm3);
        e_.sse(Sse::pandn, x64::xmm3, x64::xmm0);
        e_.sse(Sse::por, x64::xmm3, x64::xmm1);
        write_lanes(fd, dest);
    }

    // FTOI: scaled by a power of two, truncated, and limited, a positive overflow to the
    // largest integer, as conversion gives 0x80000000 for both.
    void float_to_integer(u32 ft, u32 fs, u32 dest, u32 fraction) {
        load(x64::xmm0, vf_offset(fs));
        to_host(x64::xmm0);
        if (fraction != 0) {
            e_.sse(Sse::mulps, x64::xmm0,
                   pool(offsetof(Constants, scale_up) + fraction * sizeof(VuVector)));
        }
        e_.sse(Sse::cvttps2dq, x64::xmm3, x64::xmm0);
        e_.sse(Sse::movaps, x64::xmm1, x64::xmm3);
        e_.sse(Sse::pcmpeqd, x64::xmm1, pool(offsetof(Constants, sign)));
        e_.psrad(x64::xmm0, 31);
        e_.sse(Sse::pandn, x64::xmm0, x64::xmm1); // Overflowed, and positive
        e_.sse(Sse::pxor, x64::xmm3, x64::xmm0);
        write_lanes(ft, dest);
    }

    // ITOF: converted, rounding toward zero as the PS2 mode does, then scaled down.
    void integer_to_float(u32 ft, u32 fs, u32 dest, u32 fraction) {
        load(x64::xmm0, vf_offset(fs));
        e_.sse(Sse::cvtdq2ps, x64::xmm3, x64::xmm0);
        if (fraction != 0) {
            e_.sse(Sse::mulps, x64::xmm3,
                   pool(offsetof(Constants, scale_down) + fraction * sizeof(VuVector)));
        }
        write_lanes(ft, dest);
    }

    // `dst` = keys that order `src` as ps2_float::less() does: every zero the same, and a
    // negative one's magnitude negated. XMM7 is scratch.
    void comparison_key(Xmm dst, Xmm src) {
        e_.sse(Sse::movaps, dst, src);
        e_.sse(Sse::pand, dst, pool(offsetof(Constants, magnitude)));
        e_.sse(Sse::pxor, x64::xmm7, x64::xmm7);
        e_.sse(Sse::psubd, x64::xmm7, dst); // The magnitude negated
        e_.sse(Sse::movaps, x64::xmm6, src);
        e_.psrad(x64::xmm6, 31);
        e_.sse(Sse::pand, x64::xmm7, x64::xmm6);
        e_.sse(Sse::pandn, x64::xmm6, dst);
        e_.sse(Sse::por, x64::xmm7, x64::xmm6);
        e_.sse(Sse::movaps, dst, src);
        e_.sse(Sse::pand, dst, pool(offsetof(Constants, exponent)));
        e_.sse(Sse::pcmpeqd, dst, pool(offsetof(Constants, zero)));
        e_.sse(Sse::pandn, dst, x64::xmm7);
    }

    // CLIP: X, Y and Z against W of VF[ft], made positive, six new flags on the old ones.
    void clip(u32 ft, u32 fs) {
        load(x64::xmm0, vf_offset(fs));
        splat(x64::xmm1, vf_offset(ft) + 12);
        e_.sse(Sse::pand, x64::xmm1, pool(offsetof(Constants, magnitude)));
        comparison_key(x64::xmm2, x64::xmm0);
        comparison_key(x64::xmm3, x64::xmm1);
        e_.sse(Sse::pxor, x64::xmm4, x64::xmm4);
        e_.sse(Sse::psubd, x64::xmm4, x64::xmm3); // The negative limit's key
        e_.sse(Sse::movaps, x64::xmm5, x64::xmm2);
        e_.sse(Sse::pcmpgtd, x64::xmm5, x64::xmm3); // Above the limit
        e_.sse(Sse::pcmpgtd, x64::xmm4, x64::xmm2); // Below its negative
        e_.movmskps(x64::rax, x64::xmm5);
        e_.alu(false, x64::Alu::and_, x64::rax, 7);
        e_.movmskps(x64::rcx, x64::xmm4);
        e_.alu(false, x64::Alu::and_, x64::rcx, 7);
        e_.shift(false, x64::Shift::shl, x64::rcx, 3);
        e_.alu(false, x64::Alu::or_, x64::rax, x64::rcx);
        e_.load(x64::Load::u8, x64::rax,
                {x64::r12, static_cast<s32>(offsetof(Constants, clip_flags)), x64::rax});
        e_.load32(x64::rcx, clipping_offset);
        e_.shift(false, x64::Shift::shl, x64::rcx, 6);
        e_.alu(false, x64::Alu::or_, x64::rcx, x64::rax);
        e_.alu(false, x64::Alu::and_, x64::rcx, 0xFFFFFF);
        e_.store32(clipping_offset, x64::rcx);
    }

    void load(Xmm dst, s32 offset) { e_.sse(Sse::movdqu_load, dst, x64::Mem{x64::rbx, offset}); }

    void splat(Xmm dst, s32 offset) {
        e_.load32(x64::rax, offset);
        e_.movd(dst, x64::rax);
        e_.pshufd(dst, dst, 0);
    }

    // PS2 floats in host form: exponent 0 is zero, and 255 the largest host value. XMM4 to XMM7
    // are scratch.
    void to_host(Xmm x) {
        e_.sse(Sse::movaps, x64::xmm4, x);
        e_.sse(Sse::pand, x64::xmm4, pool(offsetof(Constants, exponent)));
        e_.sse(Sse::movaps, x64::xmm5, x64::xmm4);
        e_.sse(Sse::pcmpeqd, x64::xmm5, pool(offsetof(Constants, zero)));     // Zero
        e_.sse(Sse::pcmpeqd, x64::xmm4, pool(offsetof(Constants, exponent))); // Huge
        e_.sse(Sse::movaps, x64::xmm6, x);
        e_.sse(Sse::pand, x64::xmm6, pool(offsetof(Constants, sign)));
        e_.sse(Sse::movaps, x64::xmm7, x64::xmm5);
        e_.sse(Sse::pandn, x64::xmm7, x);        // Kept where not zero
        e_.sse(Sse::pand, x64::xmm5, x64::xmm6); // The sign where zero
        e_.sse(Sse::por, x64::xmm7, x64::xmm5);
        e_.sse(Sse::por, x64::xmm6, pool(offsetof(Constants, largest)));
        e_.sse(Sse::pand, x64::xmm6, x64::xmm4);  // The signed largest where huge
        e_.sse(Sse::pandn, x64::xmm4, x64::xmm7); // Kept where not huge
        e_.sse(Sse::por, x64::xmm4, x64::xmm6);
        e_.sse(Sse::movaps, x, x64::xmm4);
    }

    // An arithmetic instruction's operand in host form, as to_host() leaves it, but for the
    // exponent of 255 alone, as the largest value with its sign. An exponent of 0 needs nothing:
    // the PS2's host mode treats denormal operands as zero, keeping their sign, as to_host() does.
    // XMM4 and XMM5 are scratch.
    void to_host_input(Xmm x) {
        e_.sse(Sse::movaps, x64::xmm4, x);
        e_.sse(Sse::pand, x64::xmm4, pool(offsetof(Constants, magnitude)));
        e_.sse(Sse::pcmpgtd, x64::xmm4, pool(offsetof(Constants, largest))); // Exponent 255
        e_.sse(Sse::movaps, x64::xmm5, x);
        e_.sse(Sse::pand, x64::xmm5, pool(offsetof(Constants, sign)));
        e_.sse(Sse::por, x64::xmm5, pool(offsetof(Constants, largest))); // The signed largest
        e_.sse(Sse::pxor, x64::xmm5, x);
        e_.sse(Sse::pand, x64::xmm5, x64::xmm4);
        e_.sse(Sse::pxor, x, x64::xmm5);
    }

    // dst = 0 - src.
    void negate(Xmm dst, Xmm src) {
        e_.sse(Sse::xorps, dst, dst);
        e_.sse(Sse::subps, dst, src);
    }

    // XMM2 = the lanes where a and b are both non-zero.
    void both_nonzero(Xmm a, Xmm b) {
        e_.sse(Sse::xorps, x64::xmm7, x64::xmm7);
        e_.sse(Sse::movaps, x64::xmm2, a);
        e_.cmpps(x64::xmm2, x64::xmm7, 4);
        e_.sse(Sse::movaps, x64::xmm5, b);
        e_.cmpps(x64::xmm5, x64::xmm7, 4);
        e_.sse(Sse::andps, x64::xmm2, x64::xmm5);
    }

    // XMM2 = the lanes where a + b could only be zero by underflowing: both non-zero, and not
    // cancelling exactly.
    void could_underflow(Xmm a, Xmm b) {
        negate(x64::xmm6, b);
        e_.sse(Sse::movaps, x64::xmm4, a);
        e_.cmpps(x64::xmm4, x64::xmm6, 0); // Cancelling
        both_nonzero(a, b);
        e_.sse(Sse::andnps, x64::xmm4, x64::xmm2);
        e_.sse(Sse::movaps, x64::xmm2, x64::xmm4);
    }

    // XMM3 = a + b.
    void sum(Xmm a, Xmm b) {
        e_.sse(Sse::movaps, x64::xmm3, a);
        e_.sse(Sse::addps, x64::xmm3, b);
    }

    // A movemask of `lanes` into `dst`, in the VU's lane order.
    void mask(Reg dst, Xmm lanes) {
        e_.movmskps(dst, lanes);
        e_.load(x64::Load::u8, dst,
                {x64::r12, static_cast<s32>(offsetof(Constants, vu_lane_order)), dst});
    }

    // EAX zero, EDX sign, ECX underflow and ESI overflow, for the lanes in DEST, of `value`,
    // with XMM2 the lanes whose zero is an underflow.
    void lane_flags(Xmm value, u32 dest) {
        e_.sse(Sse::movaps, x64::xmm4, value);
        e_.sse(Sse::pand, x64::xmm4, pool(offsetof(Constants, exponent)));
        e_.sse(Sse::pcmpeqd, x64::xmm4, pool(offsetof(Constants, zero)));
        mask(x64::rax, x64::xmm4);
        e_.sse(Sse::pand, x64::xmm4, x64::xmm2);
        mask(x64::rcx, x64::xmm4);
        mask(x64::rdx, value);
        e_.sse(Sse::movaps, x64::xmm5, value);
        e_.sse(Sse::pand, x64::xmm5, pool(offsetof(Constants, magnitude)));
        e_.sse(Sse::pcmpeqd, x64::xmm5, pool(offsetof(Constants, largest)));
        mask(x64::rsi, x64::xmm5);
        for (const Reg reg : {x64::rax, x64::rdx, x64::rcx, x64::rsi}) {
            e_.alu(false, x64::Alu::and_, reg, static_cast<s32>(dest));
        }
    }

    // `dst` = status bits Z, S, U and O for whether any lane has each, from lane_flags().
    // (x + 15) >> 4 is 1 for any four-bit x but 0.
    void any_flags(Reg dst) {
        e_.mov32(dst, 0);
        u8 bit = 0;
        for (const Reg reg : {x64::rax, x64::rdx, x64::rcx, x64::rsi}) {
            e_.mov(false, x64::rdi, reg);
            e_.alu(false, x64::Alu::add, x64::rdi, 15);
            e_.shift(false, x64::Shift::shr, x64::rdi, 4);
            if (bit != 0) {
                e_.shift(false, x64::Shift::shl, x64::rdi, bit);
            }
            e_.alu(false, x64::Alu::or_, dst, x64::rdi);
            ++bit;
        }
    }

    // MAC from lane_flags(), and the status: its flags now, and the sticky ones with R8's.
    void store_flags() {
        e_.mov(false, x64::r9, x64::rax);
        e_.mov(false, x64::r10, x64::rdx);
        e_.shift(false, x64::Shift::shl, x64::r10, 4);
        e_.alu(false, x64::Alu::or_, x64::r9, x64::r10);
        e_.mov(false, x64::r10, x64::rcx);
        e_.shift(false, x64::Shift::shl, x64::r10, 8);
        e_.alu(false, x64::Alu::or_, x64::r9, x64::r10);
        e_.mov(false, x64::r10, x64::rsi);
        e_.shift(false, x64::Shift::shl, x64::r10, 12);
        e_.alu(false, x64::Alu::or_, x64::r9, x64::r10);
        e_.store32(mac_offset, x64::r9);

        any_flags(x64::r11);
        e_.load32(x64::r9, status_offset);
        e_.alu(false, x64::Alu::and_, x64::r9, ~0xF);
        e_.alu(false, x64::Alu::or_, x64::r9, x64::r11);
        e_.alu(false, x64::Alu::or_, x64::r11, x64::r8);
        e_.shift(false, x64::Shift::shl, x64::r11, 6);
        e_.alu(false, x64::Alu::or_, x64::r9, x64::r11);
        e_.store32(status_offset, x64::r9);
    }

    Emitter& e_;
};

} // namespace

// The lower instructions that microprograms use most, compiled: integer arithmetic on VI, and
// quadword loads and stores straight to data memory, which R15 points at. A load's result waits
// on the stack until after the upper instruction, as step() defers it. Anything else, or any
// access to VU0's data, which has VU1's registers in it, goes to the interpreter.
class LowerCompiler {
public:
    LowerCompiler(Emitter& emitter, u32 data_size) : e_{emitter}, data_size_{data_size} {}

    // Before the upper instruction. Returns false to leave it to the interpreter.
    bool compile(u32 raw) {
        raw_ = raw;
        deferred_ = false;
        const u32 dest = bits(raw, 24, 21);
        const u32 ft = bits(raw, 20, 16); // Also IT
        const u32 fs = bits(raw, 15, 11); // Also IS
        const u32 id = bits(raw, 10, 6);
        const auto imm11 = static_cast<u32>(sign_extend<11>(raw & 0x7FF));
        const u32 imm15 = (bits(raw, 24, 21) << 11) | (raw & 0x7FF);

        switch (bits(raw, 31, 25)) {
        case 0x00: return data_size_ != 0 && load_quadword(ft, fs, imm11, dest, false);
        case 0x01: return data_size_ != 0 && store_quadword(fs, ft, imm11, dest, false);
        case 0x04: return data_size_ != 0 && load_integer(ft, fs, imm11, dest);
        case 0x05: return data_size_ != 0 && store_integer(ft, fs, imm11, dest);
        case 0x08: integer_immediate(ft, fs, imm15); return true;
        case 0x09: integer_immediate(ft, fs, 0u - imm15); return true;
        case lower_group: break;
        default: return false;
        }

        switch (raw & 0x3F) {
        case 0x30: integer(id, fs, ft, x64::Alu::add); return true;
        case 0x31: integer(id, fs, ft, x64::Alu::sub); return true;
        case 0x32: integer_immediate(ft, fs, static_cast<u32>(sign_extend<5>(id))); return true;
        case 0x34: integer(id, fs, ft, x64::Alu::and_); return true;
        case 0x35: integer(id, fs, ft, x64::Alu::or_); return true;
        default: break;
        }
        switch (raw & 0x7FF) {
        case 0x3FE: return data_size_ != 0 && load_integer_each(ft, fs, dest); // ILWR
        case 0x3FF: return data_size_ != 0 && store_integer(ft, fs, 0, dest); // ISWR
        case 0x37C: return data_size_ != 0 && load_quadword(ft, fs, 0, dest, true);
        case 0x37D: return data_size_ != 0 && store_quadword(fs, ft, 0, dest, true);
        case 0x33C: // MOVE
            e_.sse(x64::Sse::movdqu_load, x64::xmm0, x64::Mem{x64::rbx, vf_offset(fs)});
            defer(ft, dest);
            return true;
        case 0x33D: // MR32
            e_.sse(x64::Sse::movdqu_load, x64::xmm0, x64::Mem{x64::rbx, vf_offset(fs)});
            e_.pshufd(x64::xmm0, x64::xmm0, 0x39);
            defer(ft, dest);
            return true;
        case 0x3FC: // MTIR
            if (ft != 0) {
                e_.load(x64::Load::u16, x64::rax,
                        {x64::rbx, vf_offset(fs) + static_cast<s32>(bits(raw, 22, 21) * 4)});
                e_.store(x64::Width::b16, {x64::rbx, vi_offset(ft)}, x64::rax);
            }
            return true;
        case 0x3FD: // MFIR
            e_.load(x64::Load::s16, x64::rax, {x64::rbx, vi_offset(fs)});
            e_.movd(x64::xmm0, x64::rax);
            e_.pshufd(x64::xmm0, x64::xmm0, 0);
            defer(ft, dest);
            return true;
        case 0x67C: // MFP
            e_.load32(x64::rax, p_offset);
            e_.movd(x64::xmm0, x64::rax);
            e_.pshufd(x64::xmm0, x64::xmm0, 0);
            defer(ft, dest);
            return true;
        default: return false;
        }
    }

    // After the upper instruction, which wrote `upper_destination`: a load's result lands,
    // unless the upper instruction wrote the same register.
    void finish(u32 upper_destination) {
        if (!deferred_ || deferred_register_ == 0 || deferred_register_ == upper_destination) {
            return;
        }
        e_.sse(x64::Sse::movdqu_load, x64::xmm0, x64::Mem{x64::rsp, 0});
        e_.sse(x64::Sse::movdqu_load, x64::xmm1, x64::Mem{x64::rbx, vf_offset(deferred_register_)});
        blend(x64::xmm0, x64::xmm1, deferred_dest_);
        e_.movdqu({x64::rbx, vf_offset(deferred_register_)}, x64::xmm2);
    }

private:
    // VI[target] = VI[source] op VI[other], as a 16-bit value. VI0 can't change.
    void integer(u32 target, u32 source, u32 other, x64::Alu op) {
        if (target == 0) {
            return;
        }
        e_.load(x64::Load::u16, x64::rax, {x64::rbx, vi_offset(source)});
        e_.load(x64::Load::u16, x64::rcx, {x64::rbx, vi_offset(other)});
        e_.alu(false, op, x64::rax, x64::rcx);
        e_.store(x64::Width::b16, {x64::rbx, vi_offset(target)}, x64::rax);
    }

    void integer_immediate(u32 target, u32 source, u32 value) {
        if (target == 0) {
            return;
        }
        e_.load(x64::Load::u16, x64::rax, {x64::rbx, vi_offset(source)});
        e_.alu(false, x64::Alu::add, x64::rax, static_cast<s32>(value));
        e_.store(x64::Width::b16, {x64::rbx, vi_offset(target)}, x64::rax);
    }

    // RAX = the data memory offset of quadword VI[base] + offset, wrapped to the memory.
    void address(u32 base, u32 offset) {
        e_.load(x64::Load::u16, x64::rax, {x64::rbx, vi_offset(base)});
        e_.alu(false, x64::Alu::add, x64::rax, static_cast<s32>(offset));
        e_.shift(false, x64::Shift::shl, x64::rax, 4);
        e_.alu(false, x64::Alu::and_, x64::rax, static_cast<s32>(data_size_ - 1));
    }

    void step_after(u32 reg) {
        if (reg != 0) {
            integer_immediate(reg, reg, 1);
        }
    }

    bool load_quadword(u32 ft, u32 base, u32 offset, u32 dest, bool increment) {
        address(base, offset);
        e_.sse(x64::Sse::movdqu_load, x64::xmm0, x64::Mem{x64::r15, 0, x64::rax});
        e_.movdqu({x64::rsp, 0}, x64::xmm0);
        deferred_ = true;
        deferred_register_ = ft;
        deferred_dest_ = dest;
        if (increment) {
            step_after(base);
        }
        return true;
    }

    // XMM0 lands in VF[reg]'s lanes in DEST after the upper instruction, as a load's does.
    void defer(u32 reg, u32 dest) {
        e_.movdqu({x64::rsp, 0}, x64::xmm0);
        deferred_ = true;
        deferred_register_ = reg;
        deferred_dest_ = dest;
    }

    // ILW: the lanes in DEST are read in turn, so the last of them, the lowest bit, wins.
    bool load_integer(u32 it, u32 base, u32 offset, u32 dest) {
        if (it == 0 || dest == 0) {
            return true;
        }
        const u32 lane = 3 - static_cast<u32>(std::countr_zero(dest));
        address(base, offset);
        e_.load(x64::Load::u16, x64::rcx, {x64::r15, static_cast<s32>(lane * 4), x64::rax});
        e_.store(x64::Width::b16, {x64::rbx, vi_offset(it)}, x64::rcx);
        return true;
    }

    // ILWR, as the interpreter does it: each lane in DEST in turn, from the address VI[is] holds
    // then, which the lane before may have just changed.
    bool load_integer_each(u32 it, u32 base, u32 dest) {
        if (it == 0) {
            return true;
        }
        for (u32 lane = 0; lane < 4; ++lane) {
            if (((dest >> (3 - lane)) & 1) != 0) {
                address(base, 0);
                e_.load(x64::Load::u16, x64::rcx, {x64::r15, static_cast<s32>(lane * 4), x64::rax});
                e_.store(x64::Width::b16, {x64::rbx, vi_offset(it)}, x64::rcx);
            }
        }
        return true;
    }

    // ISW: VI[it], zero-extended, into each lane in DEST.
    bool store_integer(u32 it, u32 base, u32 offset, u32 dest) {
        address(base, offset);
        e_.load(x64::Load::u16, x64::rcx, {x64::rbx, vi_offset(it)});
        for (u32 lane = 0; lane < 4; ++lane) {
            if (((dest >> (3 - lane)) & 1) != 0) {
                e_.store(x64::Width::b32, {x64::r15, static_cast<s32>(lane * 4), x64::rax},
                         x64::rcx);
            }
        }
        return true;
    }

    bool store_quadword(u32 fs, u32 base, u32 offset, u32 dest, bool increment) {
        address(base, offset);
        e_.sse(x64::Sse::movdqu_load, x64::xmm0, x64::Mem{x64::rbx, vf_offset(fs)});
        e_.sse(x64::Sse::movdqu_load, x64::xmm1, x64::Mem{x64::r15, 0, x64::rax});
        blend(x64::xmm0, x64::xmm1, dest);
        e_.movdqu({x64::r15, 0, x64::rax}, x64::xmm2);
        if (increment) {
            step_after(base);
        }
        return true;
    }

    // XMM2 = `taken` in the lanes DEST selects, and `kept` in the rest.
    void blend(x64::Xmm taken, x64::Xmm kept, u32 dest) {
        e_.sse(x64::Sse::movaps, x64::xmm2,
               pool(offsetof(Constants, dest) + dest * sizeof(VuVector)));
        e_.sse(x64::Sse::movaps, x64::xmm3, x64::xmm2);
        e_.sse(x64::Sse::pandn, x64::xmm3, kept);
        e_.sse(x64::Sse::pand, x64::xmm2, taken);
        e_.sse(x64::Sse::por, x64::xmm2, x64::xmm3);
    }

    Emitter& e_;
    u32 data_size_;
    u32 raw_ = 0;
    bool deferred_ = false;
    u32 deferred_register_ = 0;
    u32 deferred_dest_ = 0;
};

VuJit::VuJit(std::span<u8> data, const u64* settle_at) : data_{data}, settle_at_{settle_at} {
    void* memory = mmap(nullptr, code_size, PROT_READ | PROT_WRITE | PROT_EXEC,
                        MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (memory == MAP_FAILED) {
        throw std::bad_alloc{};
    }
    buffer_ = {static_cast<u8*>(memory), code_size};
}

VuJit::~VuJit() {
    munmap(buffer_.data(), buffer_.size());
}

void VuJit::forget() {
    blocks_.clear();
    upper_ops_.clear();
    used_ = 0;
}

const VuJit::Block* VuJit::block_at(u32 pc, std::span<const u8> code) {
    const auto found = blocks_.find(pc);
    if (found != blocks_.end()) {
        const Block& block = *found->second;
        if (block.pairs * pair_size <= code.size() - pc &&
            std::memcmp(block.words.data(), code.data() + pc, block.words.size()) == 0) {
            return block.pairs != 0 ? &block : nullptr;
        }
    }
    if (buffer_.size() - used_ < largest_block_code) {
        forget();
    }
    std::unique_ptr<Block> block = compile(pc, code);
    const Block* result = block->pairs != 0 ? block.get() : nullptr;
    blocks_[pc] = std::move(block);
    return result;
}

bool is_branch(u32 lower, u32 upper) {
    const u32 opcode = bits(lower, 31, 25);
    return (upper & upper_flag_load_i) == 0 && lower != lower_nop && opcode >= 0x20 &&
           opcode <= 0x2F;
}

// Compiled code keeps the unit's cycle in R13, and in memory only around calls, which may read
// or move it.
void call_out(Emitter& e, const void* function) {
    e.store64(cycle_offset, x64::r13);
    e.call(function);
    e.load64(x64::r13, cycle_offset);
}

// The stack: a deferred load's result, then the next PC, the pairs run so far, the PC the block
// started at, and the cycle the burst ends on.
constexpr s32 next_slot = 16;
constexpr s32 executed_slot = 20;
constexpr s32 start_slot = 24;
constexpr s32 end_slot = 32;
constexpr s32 frame_size = 40; // With six pushes, this leaves the stack aligned for calls

// Works out where a branch goes, into the next PC's slot, and writes a link if it has one. The
// block started at START_SLOT's PC, and the branch is `offset` bytes into it. Targets count from
// that start, as step() counts from PC, which needn't be inside the code memory.
void compile_branch(Emitter& e, u32 raw, u32 offset) {
    const u32 is = bits(raw, 15, 11);
    const u32 it = bits(raw, 20, 16);
    const auto relative =
        static_cast<s32>(sign_extend<11>(raw & 0x7FF)) * static_cast<s32>(pair_size);
    const s32 after_delay = static_cast<s32>(offset + 2 * pair_size);
    const s32 target = static_cast<s32>(offset + pair_size) + relative;
    const x64::Mem start{x64::rsp, start_slot};
    const x64::Mem next{x64::rsp, next_slot};

    const auto from_start = [&](Reg dst, s32 delta) {
        e.load(x64::Load::u32, dst, start);
        e.alu(false, x64::Alu::add, dst, delta);
    };
    const auto link = [&] {
        if (it != 0) {
            from_start(x64::rdx, after_delay);
            e.shift(false, x64::Shift::shr, x64::rdx, 3);
            e.store(x64::Width::b16, {x64::rbx, vi_offset(it)}, x64::rdx);
        }
    };

    const u32 opcode = bits(raw, 31, 25);
    switch (opcode) {
    case 0x20: // B
    case 0x21: // BAL
        from_start(x64::rax, target);
        if (opcode == 0x21) {
            link();
        }
        break;
    case 0x24: // JR
    case 0x25: // JALR
        e.load(x64::Load::u16, x64::rax, {x64::rbx, vi_offset(is)});
        e.shift(false, x64::Shift::shl, x64::rax, 3);
        if (opcode == 0x25) {
            link();
        }
        break;
    default: {
        // The rest are conditional: taken, or on past the delay slot.
        from_start(x64::rax, after_delay);
        from_start(x64::rcx, target);
        x64::Cond taken = x64::equal;
        if (opcode == 0x28 || opcode == 0x29) {
            e.load(x64::Load::u16, x64::rdx, {x64::rbx, vi_offset(is)});
            e.load(x64::Load::u16, x64::rsi, {x64::rbx, vi_offset(it)});
            e.alu(true, x64::Alu::cmp, x64::rdx, x64::rsi);
            taken = opcode == 0x28 ? x64::equal : x64::not_equal;
        } else {
            e.load(x64::Load::s16, x64::rdx, {x64::rbx, vi_offset(is)});
            e.alu(true, x64::Alu::cmp, x64::rdx, 0);
            switch (opcode) {
            case 0x2C: taken = x64::less; break;
            case 0x2D: taken = x64::greater; break;
            case 0x2E: taken = x64::less_equal; break;
            default: taken = x64::greater_equal; break;
            }
        }
        e.cmov(false, taken, x64::rax, x64::rcx);
        break;
    }
    }
    e.store(x64::Width::b32, next, x64::rax);
}

// A block's code is an ordinary function: RBP holds the core and RBX its registers, and R13 and
// R14 hold Q from before and after a pair's lower instruction.
// The lower instructions with latency or a delay, called directly rather than through the
// interpreter's dispatch, and the flag tests inline when the flags of four cycles ago are in the
// history as they usually are, with the interpreter's way for the rest. Returns false for others.
bool VuJit::compile_timed(Emitter& e, u32 raw, u32 next_pc) {
    const u32 opcode = bits(raw, 31, 25);
    if (opcode == lower_group) {
        const u32 op = raw & 0x7FF;
        if (op == 0x3BF || op == 0x7BF) {
            e.mov(true, x64::rdi, x64::rbp);
            call_out(e, reinterpret_cast<const void*>(op == 0x3BF ? &VuJitCalls::wait_q
                                                               : &VuJitCalls::wait_p));
            return true;
        }
        if (op >= 0x3BC && op <= 0x3BE) {
            const VuUpperOp& decoded = upper_ops_.emplace_back(decode_vu_upper(raw));
            e.mov(true, x64::rdi, x64::rbp);
            e.mov64(x64::rsi, reinterpret_cast<u64>(&decoded));
            e.mov32(x64::rdx, VuJitCalls::division_latency(raw));
            call_out(e, reinterpret_cast<const void*>(&VuJitCalls::divide));
            return true;
        }
        return false;
    }

    // Which flags each test reads, at what offset into a history entry, and where it writes.
    s32 field = 0;
    switch (opcode) {
    case 0x10: case 0x12: case 0x13: case 0x1C: field = 16; break; // Clipping
    case 0x14: case 0x16: case 0x17: field = 12; break;            // Status
    case 0x18: case 0x1A: case 0x1B: field = 8; break;             // MAC
    default: return false;
    }
    const u32 it = bits(raw, 20, 16);
    const u32 is = bits(raw, 15, 11);
    const u32 imm12 = (bit(raw, 21) ? 0x800u : 0) | (raw & 0x7FF);
    const u32 imm24 = raw & 0xFFFFFF;
    const bool clipping_test = opcode == 0x10 || opcode == 0x12 || opcode == 0x13;
    const u32 target = clipping_test ? 1 : it;

    // The entry stamped with this cycle less three is the one VuCore::visible_flags() picks.
    e.mov(true, x64::rax, x64::r13);
    e.alu(true, x64::Alu::sub, x64::rax, 3);
    const x64::Label too_early = e.jump(x64::less_equal);
    e.mov(false, x64::rcx, x64::rax);
    e.alu(false, x64::Alu::and_, x64::rcx, 7);
    e.shift(false, x64::Shift::shl, x64::rcx, 5);
    e.load(x64::Load::u64, x64::rdx, {x64::rbx, history_offset, x64::rcx});
    e.alu(true, x64::Alu::cmp, x64::rdx, x64::rax);
    const x64::Label missing = e.jump(x64::not_equal);
    e.load(x64::Load::u32, x64::rdx, {x64::rbx, history_offset + field, x64::rcx});
    if (opcode == 0x18 || opcode == 0x1A || opcode == 0x1B) {
        e.load(x64::Load::u16, x64::rcx, {x64::rbx, vi_offset(is)});
    }
    switch (opcode) {
    case 0x10: // FCEQ
        e.alu(false, x64::Alu::and_, x64::rdx, 0xFFFFFF);
        e.alu(false, x64::Alu::cmp, x64::rdx, static_cast<s32>(imm24));
        e.set(x64::equal, x64::rax);
        break;
    case 0x12: // FCAND
        e.alu(false, x64::Alu::and_, x64::rdx, static_cast<s32>(imm24));
        e.set(x64::not_equal, x64::rax);
        break;
    case 0x13: // FCOR
        e.alu(false, x64::Alu::or_, x64::rdx, static_cast<s32>(imm24));
        e.alu(false, x64::Alu::and_, x64::rdx, 0xFFFFFF);
        e.alu(false, x64::Alu::cmp, x64::rdx, 0xFFFFFF);
        e.set(x64::equal, x64::rax);
        break;
    case 0x1C: // FCGET
        e.alu(false, x64::Alu::and_, x64::rdx, 0xFFF);
        e.mov(false, x64::rax, x64::rdx);
        break;
    case 0x14: // FSEQ
        e.alu(false, x64::Alu::and_, x64::rdx, 0xFFF);
        e.alu(false, x64::Alu::cmp, x64::rdx, static_cast<s32>(imm12));
        e.set(x64::equal, x64::rax);
        break;
    case 0x16: // FSAND
        e.alu(false, x64::Alu::and_, x64::rdx, static_cast<s32>(0xFFF & imm12));
        e.mov(false, x64::rax, x64::rdx);
        break;
    case 0x17: // FSOR
        e.alu(false, x64::Alu::and_, x64::rdx, 0xFFF);
        e.alu(false, x64::Alu::or_, x64::rdx, static_cast<s32>(imm12));
        e.mov(false, x64::rax, x64::rdx);
        break;
    case 0x18: // FMEQ
        e.alu(false, x64::Alu::and_, x64::rdx, 0xFFFF);
        e.alu(false, x64::Alu::cmp, x64::rdx, x64::rcx);
        e.set(x64::equal, x64::rax);
        break;
    case 0x1A: // FMAND
        e.alu(false, x64::Alu::and_, x64::rdx, x64::rcx);
        e.mov(false, x64::rax, x64::rdx);
        break;
    default: // FMOR
        e.alu(false, x64::Alu::and_, x64::rdx, 0xFFFF);
        e.alu(false, x64::Alu::or_, x64::rdx, x64::rcx);
        e.mov(false, x64::rax, x64::rdx);
        break;
    }
    if (target != 0) {
        e.store(x64::Width::b16, {x64::rbx, vi_offset(target)}, x64::rax);
    }
    const x64::Label done = e.jump();
    e.bind(too_early);
    e.bind(missing);
    e.mov(true, x64::rdi, x64::rbp);
    e.mov32(x64::rsi, raw);
    e.mov32(x64::rdx, next_pc);
    call_out(e, reinterpret_cast<const void*>(&VuJitCalls::lower));
    e.bind(done);
    return true;
}

std::unique_ptr<VuJit::Block> VuJit::compile(u32 pc, std::span<const u8> code) {
    auto block = std::make_unique<Block>(Block{pc, 0, {}, nullptr});

    // Up to a branch and its delay slot, or anything else the interpreter must run.
    u32 pairs = 0;
    bool branches = false;
    const auto fits = [&](u32 count) { return pc + count * pair_size <= code.size(); };
    while (pairs + 1 < longest_block && fits(pairs + 1)) {
        const u32 at = pc + pairs * pair_size;
        const u32 lower = word_at(code, at);
        const u32 upper = word_at(code, at + 4);
        if (is_branch(lower, upper)) {
            const bool upper_ok = ends_block(lower_nop, upper) == false;
            const u32 delay_lower = word_at(code, at + pair_size);
            const u32 delay_upper = word_at(code, at + pair_size + 4);
            if (upper_ok && fits(pairs + 2) && !is_branch(delay_lower, delay_upper) &&
                !ends_block(delay_lower, delay_upper)) {
                pairs += 2;
                branches = true;
            }
            break;
        }
        if (ends_block(lower, upper)) {
            break;
        }
        ++pairs;
    }
    block->words.assign(code.begin() + pc, code.begin() + pc + std::max<u32>(pairs, 1) * pair_size);
    if (pairs == 0) {
        return block;
    }

    Emitter e{buffer_.subspan(used_, largest_block_code)};
    // Six pushes and 24 bytes, for a deferred load's result, leave the stack aligned for calls.
    e.push(x64::rbx);
    e.push(x64::rbp);
    e.push(x64::r12);
    e.push(x64::r13);
    e.push(x64::r14);
    e.push(x64::r15);
    e.alu(true, x64::Alu::sub, x64::rsp, frame_size);
    e.mov(true, x64::rbp, x64::rdi);
    e.mov(true, x64::rbx, x64::rsi);
    e.mov64(x64::r12, reinterpret_cast<u64>(&constants));
    e.mov64(x64::r15, reinterpret_cast<u64>(data_.data()));
    e.mov64(x64::r14, reinterpret_cast<u64>(settle_at_));
    e.load64(x64::r13, cycle_offset);
    e.store(x64::Width::b32, {x64::rsp, start_slot}, x64::rdx);
    e.mov(false, x64::rcx, x64::rcx); // The budget, zero-extended
    e.alu(true, x64::Alu::add, x64::rcx, x64::r13);
    e.store(x64::Width::b64, {x64::rsp, end_slot}, x64::rcx);
    e.mov32(x64::rax, 0);
    e.store(x64::Width::b32, {x64::rsp, executed_slot}, x64::rax);
    LowerCompiler lowers{e, static_cast<u32>(data_.size())};
    // What's in host form is known only from the block's start, where a pass goes round too.
    HostForm host_form;
    const std::size_t top = e.size();

    // Data hazards, as VuCore::step() waits for them, but checked only where a stall can happen:
    // in the first three pairs, which may read what came before the block, and within three
    // pairs of a write in it. Dynamic stalls only lengthen the distances. Likewise a write's ready
    // cycle is recorded only where something could read it too soon: in the last three pairs,
    // which the next block or pass may read, or when a pair within three reads it.
    std::vector<VuAccess> accesses(pairs);
    for (u32 index = 0; index < pairs; ++index) {
        const u32 at = pc + index * pair_size;
        accesses[index] = vu_access(word_at(code, at), word_at(code, at + 4));
    }
    std::array<std::array<s32, 4>, 32> last_write;
    for (auto& lanes : last_write) {
        lanes.fill(-1);
    }
    std::array<s32, 16> last_load;
    last_load.fill(-1);
    const auto reads_soon = [&](u32 index, u32 reg, u32 lanes) {
        for (u32 later = index + 1; later < pairs && later <= index + 3; ++later) {
            const VuAccess& next = accesses[later];
            for (u32 n = 0; n < next.read_count; ++n) {
                if (next.reads[n].reg == reg && (next.reads[n].lanes & lanes) != 0) {
                    return true;
                }
            }
        }
        return false;
    };
    const auto loads_soon = [&](u32 index, u32 reg) {
        for (u32 later = index + 1; later < pairs && later <= index + 3; ++later) {
            if (((accesses[later].vi_reads >> reg) & 1) != 0) {
                return true;
            }
        }
        return false;
    };

    // Where the burst's cycles run out, the block stops before the next pair, as
    // VuCore::run_cycles() steps no further: a VIF may write data memory then, and when the next
    // burst starts decides when XGKICK's packets go. The flags and ready cycles the pairs after
    // may need are recorded before each place it may stop, as at the block's end. A branch's
    // delay slot goes with it, so the block stops before the branch instead if the two mightn't
    // both fit: the branch's cycle, its stall of up to three, and the slot's. Stopping early is
    // always safe, since the pairs left are stepped; before the first pair the caller steps it.
    std::vector<bool> exit_before(pairs, true);
    exit_before[0] = false; // The caller only starts a block with cycles left
    std::vector<u32> exit_slack(pairs, 0);
    if (branches) {
        exit_before[pairs - 1] = false;
        exit_before[pairs - 2] = true;
        exit_slack[pairs - 2] = vu_result_latency;
    }
    const auto exit_within = [&](u32 index, u32 distance) {
        for (u32 later = index + 1; later < pairs && later <= index + distance; ++later) {
            if (exit_before[later]) {
                return true;
            }
        }
        return false;
    };

    // A test reads the flags of the last pair stamped four or more cycles before it, which, as
    // each pair takes a cycle at least, is one of the four pairs before it. So a pair's flags go
    // into the history only where a test follows within four pairs, or the block ends within
    // four, after which the next block or the interpreter may test them. The others' entries
    // could never be picked.
    std::vector<bool> flags_read(pairs, false);
    for (u32 index = 0; index < pairs; ++index) {
        const u32 lower = word_at(code, pc + index * pair_size);
        const u32 upper = word_at(code, pc + index * pair_size + 4);
        const u32 opcode = bits(lower, 31, 25);
        const bool test = (upper & upper_flag_load_i) == 0 && lower != lower_nop &&
                          (opcode == 0x10 || (opcode >= 0x12 && opcode <= 0x14) || opcode == 0x16 ||
                           opcode == 0x17 || opcode == 0x18 || opcode == 0x1A || opcode == 0x1B ||
                           opcode == 0x1C);
        if (test) {
            for (u32 before = index >= 4 ? index - 4 : 0; before < index; ++before) {
                flags_read[before] = true;
            }
        }
    }
    for (u32 index = pairs >= 4 ? pairs - 4 : 0; index < pairs; ++index) {
        flags_read[index] = true;
    }
    for (u32 index = 0; index < pairs; ++index) {
        flags_read[index] = flags_read[index] || exit_within(index, 4);
    }
    std::vector<x64::Label> exits; // To the end, from before a pair the burst has no time for

    for (u32 index = 0; index < pairs; ++index) {
        const u32 at = pc + index * pair_size;
        const u32 lower = word_at(code, at);
        const u32 upper = word_at(code, at + 4);
        const bool load_i = (upper & upper_flag_load_i) != 0;
        const bool branch = branches && index == pairs - 2;
        bool has_lower = !load_i && lower != lower_nop && !branch;
        const VuAccess& access = accesses[index];
        if (exit_before[index]) {
            // The burst's time is up: back with this pair next, and the pairs before it run.
            e.load(x64::Load::u64, x64::rdx, {x64::rsp, end_slot});
            e.mov(true, x64::rax, x64::r13);
            e.alu(true, x64::Alu::add, x64::rax, static_cast<s32>(exit_slack[index]));
            e.alu(true, x64::Alu::cmp, x64::rax, x64::rdx);
            const x64::Label in_time = e.jump(x64::below);
            e.load(x64::Load::u32, x64::rax, {x64::rsp, start_slot});
            e.alu(false, x64::Alu::add, x64::rax, static_cast<s32>(index * pair_size));
            e.load(x64::Load::u32, x64::rcx, {x64::rsp, executed_slot});
            e.alu(false, x64::Alu::add, x64::rcx, static_cast<s32>(index));
            e.store(x64::Width::b32, {x64::rsp, executed_slot}, x64::rcx);
            exits.push_back(e.jump());
            e.bind(in_time);
        }
        const auto could_stall = [&](s32 writer) {
            return writer < 0 ? index < 3 : static_cast<s32>(index) - writer < 4;
        };
        std::vector<s32> waits; // Offsets of ready cycles to wait for
        for (u32 n = 0; n < access.read_count; ++n) {
            const VuAccess::Fields& fields = access.reads[n];
            for (u32 lane = 0; lane < 4; ++lane) {
                if (((fields.lanes >> (3 - lane)) & 1) != 0 &&
                    could_stall(last_write[fields.reg][lane])) {
                    waits.push_back(vf_ready_offset(fields.reg, lane));
                }
            }
        }
        for (u32 reg = 1; reg < 16; ++reg) {
            if (((access.vi_reads >> reg) & 1) != 0 && could_stall(last_load[reg])) {
                waits.push_back(vi_ready_offset(reg));
            }
        }
        if (!waits.empty()) {
            for (const s32 offset : waits) {
                e.load(x64::Load::u64, x64::rdx, {x64::rbx, offset});
                e.alu(true, x64::Alu::cmp, x64::r13, x64::rdx);
                e.cmov(true, x64::below, x64::r13, x64::rdx);
            }
        }
        for (u32 n = 0; n < access.write_count; ++n) {
            const VuAccess::Fields& fields = access.writes[n];
            for (u32 lane = 0; lane < 4; ++lane) {
                if (((fields.lanes >> (3 - lane)) & 1) != 0) {
                    last_write[fields.reg][lane] = static_cast<s32>(index);
                }
            }
        }
        for (u32 reg = 1; reg < 16; ++reg) {
            if (((access.vi_loads >> reg) & 1) != 0) {
                last_load[reg] = static_cast<s32>(index);
            }
        }
        std::vector<s32> results; // Offsets of ready cycles to record
        const bool near_end = index + 3 >= pairs || exit_within(index, 3);
        for (u32 n = 0; n < access.write_count; ++n) {
            const VuAccess::Fields& fields = access.writes[n];
            if (near_end || reads_soon(index, fields.reg, fields.lanes)) {
                for (u32 lane = 0; lane < 4; ++lane) {
                    if (((fields.lanes >> (3 - lane)) & 1) != 0) {
                        results.push_back(vf_ready_offset(fields.reg, lane));
                    }
                }
            }
        }
        for (u32 reg = 1; reg < 16; ++reg) {
            if (((access.vi_loads >> reg) & 1) != 0 && (near_end || loads_soon(index, reg))) {
                results.push_back(vi_ready_offset(reg));
            }
        }

        // Q or P whose time has come lands first, as VuCore::step() settles it.
        e.load(x64::Load::u64, x64::rdx, {x64::r14, 0});
        e.alu(true, x64::Alu::cmp, x64::r13, x64::rdx);
        const x64::Label not_yet = e.jump(x64::below);
        e.mov(true, x64::rdi, x64::rbp);
        call_out(e, reinterpret_cast<const void*>(&VuJitCalls::settle));
        e.bind(not_yet);
        if (branch) {
            compile_branch(e, lower, index * pair_size);
        }
        const bool timed = has_lower && compile_timed(e, lower, at + pair_size);
        const bool native_lower = has_lower && !timed && lowers.compile(lower);
        has_lower = has_lower && !native_lower && !timed;

        if (has_lower) {
            host_form.forget(); // The interpreter's lower instruction may write anything
            e.mov(true, x64::rdi, x64::rbp);
            e.mov32(x64::rsi, lower);
            e.mov32(x64::rdx, at + pair_size);
            call_out(e, reinterpret_cast<const void*>(&VuJitCalls::lower));
        }
        const std::optional<VuArithmetic> arithmetic =
            exact_vu_floats() ? std::nullopt : vu_arithmetic_of(upper);
        // The pair's other writes, its lower instruction's landing after the upper one, aren't in
        // host form, unless the upper instruction writes the same register, which then wins.
        const u32 upper_target =
            arithmetic && (arithmetic->to_accumulator || arithmetic->fields.fd != 0)
                ? (arithmetic->to_accumulator ? HostForm::accumulator : arithmetic->fields.fd)
                : HostForm::accumulator + 1;
        if (arithmetic) {
            ArithmeticCompiler{e}.compile(*arithmetic, host_form);
        } else if (!exact_vu_floats() && ArithmeticCompiler{e}.compile_other(upper)) {
        } else if ((upper & 0x7FF) != upper_nop) {
            host_form.forget(); // The interpreter may write anything, ACC too
            const VuUpperOp& op = upper_ops_.emplace_back(decode_vu_upper(upper));
            e.mov(true, x64::rdi, x64::rbp);
            e.mov64(x64::rsi, reinterpret_cast<u64>(&op));
            call_out(e, reinterpret_cast<const void*>(&VuJitCalls::upper));
        }
        if (has_lower) {
            e.mov(true, x64::rdi, x64::rbp);
            e.mov32(x64::rsi, VuJitCalls::upper_destination(upper));
            call_out(e, reinterpret_cast<const void*>(&VuJitCalls::finish));
        }
        if (native_lower) {
            lowers.finish(VuJitCalls::upper_destination(upper));
        }
        for (u32 n = 0; n < access.write_count; ++n) {
            if (access.writes[n].reg != upper_target) {
                host_form.lanes[access.writes[n].reg] &= static_cast<u8>(~access.writes[n].lanes);
            }
        }
        host_form.lanes[0] = 0xF;
        if (load_i) {
            e.store32(i_offset, lower);
        }
        if (!results.empty()) {
            e.mov(true, x64::rax, x64::r13);
            e.alu(true, x64::Alu::add, x64::rax, static_cast<s32>(vu_result_latency));
            for (const s32 offset : results) {
                e.store(x64::Width::b64, {x64::rbx, offset}, x64::rax);
            }
        }
        // Flags are read four cycles late, so each pair's that may be read go into the history,
        // inline, as VuCore::record_flags() does it, stamped with the cycle the pair ends on.
        e.alu(true, x64::Alu::add, x64::r13, 1);
        if (!flags_read[index]) {
            continue;
        }
        e.mov(true, x64::rax, x64::r13);
        e.mov(false, x64::rcx, x64::rax);
        e.alu(false, x64::Alu::and_, x64::rcx, 7);
        e.shift(false, x64::Shift::shl, x64::rcx, 5);
        e.store(x64::Width::b64, {x64::rbx, history_offset, x64::rcx}, x64::rax);
        for (const auto& [from, to] : {std::pair{mac_offset, history_offset + 8},
                                       {status_offset, history_offset + 12},
                                       {clipping_offset, history_offset + 16}}) {
            e.load32(x64::rdx, from);
            e.store(x64::Width::b32, {x64::rbx, to, x64::rcx}, x64::rdx);
        }
    }

    // The pairs run, and where to go next: past the block, or where its branch went. A branch
    // back to the start goes round again while another pass fits the budget.
    e.load(x64::Load::u32, x64::rcx, {x64::rsp, executed_slot});
    e.alu(false, x64::Alu::add, x64::rcx, static_cast<s32>(pairs));
    e.store(x64::Width::b32, {x64::rsp, executed_slot}, x64::rcx);
    if (branches) {
        e.load(x64::Load::u32, x64::rax, {x64::rsp, next_slot});
        e.compare({x64::rsp, start_slot}, x64::rax);
        const x64::Label elsewhere = e.jump(x64::not_equal);
        e.load(x64::Load::u64, x64::rdx, {x64::rsp, end_slot});
        e.alu(true, x64::Alu::cmp, x64::r13, x64::rdx);
        const x64::Label full = e.jump(x64::above_equal);
        e.patch(e.jump(), top);
        e.bind(elsewhere);
        e.bind(full);
    } else {
        e.load(x64::Load::u32, x64::rax, {x64::rsp, start_slot});
        e.alu(false, x64::Alu::add, x64::rax, static_cast<s32>(pairs * pair_size));
    }
    for (const x64::Label exit : exits) {
        e.bind(exit);
    }
    e.load(x64::Load::u32, x64::rcx, {x64::rsp, executed_slot});
    e.shift(true, x64::Shift::shl, x64::rcx, 32);
    e.alu(true, x64::Alu::or_, x64::rax, x64::rcx);

    e.store64(cycle_offset, x64::r13);
    e.alu(true, x64::Alu::add, x64::rsp, frame_size);
    e.pop(x64::r15);
    e.pop(x64::r14);
    e.pop(x64::r13);
    e.pop(x64::r12);
    e.pop(x64::rbp);
    e.pop(x64::rbx);
    e.ret();

    if (e.overflowed()) {
        block->pairs = 0; // Too big, so the interpreter runs it
        return block;
    }
    block->pairs = pairs;
    block->code = reinterpret_cast<Code>(buffer_.data() + used_);
    used_ = (used_ + e.size() + 15) & ~std::size_t{15};
    return block;
}
