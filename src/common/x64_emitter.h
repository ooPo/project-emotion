#pragma once

#include "common/types.h"

#include <cassert>
#include <cstddef>
#include <cstring>
#include <initializer_list>
#include <optional>
#include <span>

// Writes x86-64 machine code into a buffer. It covers only what the JITs need: moves between
// registers and memory based at RBX, integer arithmetic, shifts, compares, conditional moves and
// jumps, calls to C++, and the SSE instructions that the VU JIT does its vectors with.
namespace x64 {

enum Reg : u8 {
    rax = 0,
    rcx = 1,
    rdx = 2,
    rbx = 3,
    rsp = 4,
    rbp = 5,
    rsi = 6,
    rdi = 7,
    r8 = 8,
    r9 = 9,
    r10 = 10,
    r11 = 11,
    r12 = 12,
    r13 = 13,
    r14 = 14,
    r15 = 15,
};

// SSE registers. Only the first eight, which need no REX prefix of their own.
enum Xmm : u8 { xmm0, xmm1, xmm2, xmm3, xmm4, xmm5, xmm6, xmm7 };

// SSE operations between two registers, or a register and memory, by their prefix and opcode
// after 0F. The destination is the first operand.
enum class Sse : u16 {
    movdqu_load = 0xF36F, // F3 0F 6F
    movaps = 0x0028,
    addps = 0x0058,
    subps = 0x005C,
    mulps = 0x0059,
    andps = 0x0054,
    andnps = 0x0055,
    orps = 0x0056,
    xorps = 0x0057,
    pand = 0x66DB,
    pandn = 0x66DF,
    por = 0x66EB,
    pxor = 0x66EF,
    pcmpeqd = 0x6676,
    psubd = 0x66FA,
    pcmpgtd = 0x6666,
    cvttps2dq = 0xF35B, // F3 0F 5B
    cvtdq2ps = 0x005B,
};

// Condition codes, as they appear in Jcc, SETcc and CMOVcc.
enum Cond : u8 {
    overflow = 0x0,
    below = 0x2,
    above_equal = 0x3,
    equal = 0x4,
    not_equal = 0x5,
    below_equal = 0x6,
    above = 0x7,
    sign = 0x8,
    not_sign = 0x9,
    less = 0xC,
    greater_equal = 0xD,
    less_equal = 0xE,
    greater = 0xF,
};

// Group 1 arithmetic, by the opcode of its register form and the /digit of its immediate form.
enum class Alu : u8 { add = 0, or_ = 1, and_ = 4, sub = 5, xor_ = 6, cmp = 7 };

// Group 2 shifts, by /digit.
enum class Shift : u8 { shl = 4, shr = 5, sar = 7 };

// A memory operand: base + index + offset. The index may be left out.
struct Mem {
    Reg base;
    s32 offset = 0;
    std::optional<Reg> index = std::nullopt;
};

// Widths of memory accesses, and how a narrow load fills the rest of its register.
enum class Load : u8 { s8, u8, s16, u16, s32, u32, u64 };
enum class Width : u8 { b8, b16, b32, b64 };

// A place in the code that a jump can be pointed at later.
struct Label {
    std::size_t at;
};

class Emitter {
public:
    explicit Emitter(std::span<u8> buffer) : buffer_{buffer} {}

    std::size_t size() const { return used_; }
    bool overflowed() const { return overflowed_; }
    u8* at(std::size_t offset) const { return buffer_.data() + offset; }

    // Where the next byte goes, for code assembled elsewhere for that address.
    const u8* here() const { return buffer_.data() + used_; }
    // Appends code assembled elsewhere.
    void append(std::span<const u8> code) {
        for (const u8 value : code) {
            byte(value);
        }
    }

    // Loads and stores of a field at an offset from RBX, the guest state.
    void load64(Reg dst, s32 offset) { memory(true, 0x8B, dst, offset); }
    void load32(Reg dst, s32 offset) { memory(false, 0x8B, dst, offset); }
    void store64(s32 offset, Reg src) { memory(true, 0x89, src, offset); }
    void store32(s32 offset, Reg src) { memory(false, 0x89, src, offset); }

    void store32(s32 offset, u32 value) {
        memory(false, 0xC7, Reg{0}, offset);
        u32_(value);
    }
    // The value is sign-extended to 64 bits.
    void store64(s32 offset, s32 value) {
        memory(true, 0xC7, Reg{0}, offset);
        u32_(static_cast<u32>(value));
    }
    void store8(s32 offset, u8 value) {
        memory(false, 0xC6, Reg{0}, offset);
        byte(value);
    }

    void mov64(Reg dst, u64 value) {
        rex(true, 0, 0, dst);
        byte(0xB8 + (dst & 7));
        u64_(value);
    }
    // Zero-extends into the whole register.
    void mov32(Reg dst, u32 value) {
        rex(false, 0, 0, dst);
        byte(0xB8 + (dst & 7));
        u32_(value);
    }
    void mov(bool wide, Reg dst, Reg src) { register_op(wide, 0x89, src, dst); }

    // Sign-extends the low 32 bits of `src` into all of `dst`.
    void movsxd(Reg dst, Reg src) {
        rex(true, dst, 0, src);
        byte(0x63);
        modrm(3, dst, src);
    }

    void alu(bool wide, Alu op, Reg dst, Reg src) {
        register_op(wide, static_cast<u8>(static_cast<u8>(op) * 8 + 1), src, dst);
    }
    void alu(bool wide, Alu op, Reg dst, s32 value) {
        rex(wide, 0, 0, dst);
        byte(0x81);
        modrm(3, static_cast<u8>(op), dst);
        u32_(static_cast<u32>(value));
    }

    void shift(bool wide, Shift op, Reg reg, u8 count) {
        rex(wide, 0, 0, reg);
        byte(0xC1);
        modrm(3, static_cast<u8>(op), reg);
        byte(count);
    }
    // Shifts by CL.
    void shift(bool wide, Shift op, Reg reg) {
        rex(wide, 0, 0, reg);
        byte(0xD3);
        modrm(3, static_cast<u8>(op), reg);
    }

    // dst *= src, the low half of the product, signed or not.
    void imul(bool wide, Reg dst, Reg src) {
        rex(wide, dst, 0, src);
        byte(0x0F);
        byte(0xAF);
        modrm(3, dst, src);
    }

    void not_(bool wide, Reg reg) {
        rex(wide, 0, 0, reg);
        byte(0xF7);
        modrm(3, 2, reg);
    }

    void test(bool wide, Reg a, Reg b) { register_op(wide, 0x85, b, a); }

    // Sets the low byte of `dst` from a condition, then zero-extends it. `dst` must be RAX, RCX
    // or RDX.
    void set(Cond cond, Reg dst) {
        assert(dst <= rdx);
        byte(0x0F);
        byte(0x90 + cond);
        modrm(3, 0, dst);
        byte(0x0F);
        byte(0xB6);
        modrm(3, dst, dst);
    }

    void cmov(bool wide, Cond cond, Reg dst, Reg src) {
        rex(wide, dst, 0, src);
        byte(0x0F);
        byte(0x40 + cond);
        modrm(3, dst, src);
    }

    // A jump to be bound later.
    Label jump(Cond cond) {
        byte(0x0F);
        byte(0x80 + cond);
        u32_(0);
        return {used_};
    }
    Label jump() {
        byte(0xE9);
        u32_(0);
        return {used_};
    }
    // Points a jump at the current position.
    void bind(Label label) { patch(label, used_); }
    // Points a jump at an earlier position.
    void patch(Label label, std::size_t target) {
        if (overflowed_) {
            return;
        }
        const auto relative = static_cast<s32>(static_cast<std::ptrdiff_t>(target) -
                                               static_cast<std::ptrdiff_t>(label.at));
        std::memcpy(buffer_.data() + label.at - 4, &relative, sizeof(relative));
    }
    void jump_to(const void* target) {
        byte(0xE9);
        const auto relative =
            static_cast<s32>(static_cast<const u8*>(target) - (buffer_.data() + used_ + 4));
        u32_(static_cast<u32>(relative));
    }
    // Jumps to the address in a register.
    void jump_to(Reg reg) {
        rex(false, 0, 0, reg);
        byte(0xFF);
        modrm(3, 4, reg);
    }

    // Loads from any memory operand into a 64-bit register, extended as asked.
    void load(Load kind, Reg dst, Mem at) {
        switch (kind) {
        case Load::s8: address(true, {0x0F, 0xBE}, dst, at); break;
        case Load::u8: address(false, {0x0F, 0xB6}, dst, at); break;
        case Load::s16: address(true, {0x0F, 0xBF}, dst, at); break;
        case Load::u16: address(false, {0x0F, 0xB7}, dst, at); break;
        case Load::s32: address(true, {0x63}, dst, at); break;
        case Load::u32: address(false, {0x8B}, dst, at); break;
        case Load::u64: address(true, {0x8B}, dst, at); break;
        }
    }

    // Stores the low part of `src`. For a byte, `src` must be RAX, RCX, RDX or RBX.
    void store(Width width, Mem at, Reg src) {
        switch (width) {
        case Width::b8: address(false, {0x88}, src, at); break;
        case Width::b16:
            byte(0x66);
            address(false, {0x89}, src, at);
            break;
        case Width::b32: address(false, {0x89}, src, at); break;
        case Width::b64: address(true, {0x89}, src, at); break;
        }
    }

    // Compares a 32-bit value in memory with a register.
    void compare(Mem at, Reg reg) { address(false, {0x39}, reg, at); }

    void call(const void* function) {
        mov64(rax, reinterpret_cast<u64>(function));
        byte(0xFF);
        modrm(3, 2, rax);
    }
    // Calls code in the same buffer, within 2 GB.
    void call_near(const u8* target) {
        byte(0xE8);
        const auto relative =
            static_cast<s32>(target - (buffer_.data() + used_ + 4));
        u32_(static_cast<u32>(relative));
    }

    // dst = dst op src, or dst op memory.
    void sse(Sse op, Xmm dst, Xmm src) {
        sse_prefix(op);
        rex(false, dst, 0, src);
        byte(0x0F);
        byte(static_cast<u8>(op));
        modrm(3, dst, src);
    }
    void sse(Sse op, Xmm dst, Mem at) {
        sse_prefix(op);
        address(false, {0x0F, static_cast<u8>(op)}, Reg{dst}, at);
    }
    // MOVDQU to memory.
    void movdqu(Mem at, Xmm src) {
        byte(0xF3);
        address(false, {0x0F, 0x7F}, Reg{src}, at);
    }
    // The low 32 bits of a general register into an XMM register, the rest zeroed, and back.
    void movd(Xmm dst, Reg src) {
        byte(0x66);
        rex(false, dst, 0, src);
        byte(0x0F);
        byte(0x6E);
        modrm(3, dst, src);
    }
    void movd(Reg dst, Xmm src) {
        byte(0x66);
        rex(false, src, 0, dst);
        byte(0x0F);
        byte(0x7E);
        modrm(3, src, dst);
    }
    // The sign bits of four floats, into the low bits of a general register.
    void movmskps(Reg dst, Xmm src) {
        rex(false, dst, 0, src);
        byte(0x0F);
        byte(0x50);
        modrm(3, dst, src);
    }
    void pshufd(Xmm dst, Xmm src, u8 order) {
        byte(0x66);
        byte(0x0F);
        byte(0x70);
        modrm(3, dst, src);
        byte(order);
    }
    // PSRAD by a count: each 32-bit lane shifted right, arithmetically.
    void psrad(Xmm dst, u8 count) {
        byte(0x66);
        byte(0x0F);
        byte(0x72);
        modrm(3, 4, dst);
        byte(count);
    }
    // CMPPS, by its predicate: 0 equal, 4 not equal.
    void cmpps(Xmm dst, Xmm src, u8 predicate) {
        byte(0x0F);
        byte(0xC2);
        modrm(3, dst, src);
        byte(predicate);
    }

    void push(Reg reg) {
        rex(false, 0, 0, reg);
        byte(0x50 + (reg & 7));
    }
    void pop(Reg reg) {
        rex(false, 0, 0, reg);
        byte(0x58 + (reg & 7));
    }
    void ret() { byte(0xC3); }

private:
    void sse_prefix(Sse op) {
        const auto prefix = static_cast<u8>(static_cast<u16>(op) >> 8);
        if (prefix != 0) {
            byte(prefix);
        }
    }

    void byte(u8 value) {
        if (used_ < buffer_.size()) {
            buffer_[used_] = value;
        } else {
            overflowed_ = true;
        }
        ++used_;
    }
    void u32_(u32 value) {
        for (int i = 0; i < 4; ++i) {
            byte(static_cast<u8>(value >> (i * 8)));
        }
    }
    void u64_(u64 value) {
        for (int i = 0; i < 8; ++i) {
            byte(static_cast<u8>(value >> (i * 8)));
        }
    }

    // REX is needed for 64-bit operands and the upper eight registers.
    void rex(bool wide, u8 reg, u8 index, u8 base) {
        const u8 value = static_cast<u8>(0x40 | (wide ? 8 : 0) | ((reg & 8) >> 1) |
                                         ((index & 8) >> 2) | ((base & 8) >> 3));
        if (value != 0x40) {
            byte(value);
        }
    }
    void modrm(u8 mod, u8 reg, u8 rm) {
        byte(static_cast<u8>((mod << 6) | ((reg & 7) << 3) | (rm & 7)));
    }
    void register_op(bool wide, u8 opcode, Reg reg, Reg rm) {
        rex(wide, reg, 0, rm);
        byte(opcode);
        modrm(3, reg, rm);
    }
    // Any memory operand, always through a SIB byte and with a 32-bit offset, which keeps one
    // encoding for every base, RSP and R12 included.
    void address(bool wide, std::initializer_list<u8> opcode, Reg reg, Mem at) {
        constexpr u8 no_index = 4;
        // RSP can't be an index: its number in the SIB byte means there's none.
        assert(!at.index || *at.index != x64::rsp);
        const u8 index = at.index ? static_cast<u8>(*at.index) : no_index;
        rex(wide, reg, at.index ? index : 0, at.base);
        for (const u8 part : opcode) {
            byte(part);
        }
        modrm(2, reg, 4);
        byte(static_cast<u8>(((index & 7) << 3) | (at.base & 7)));
        u32_(static_cast<u32>(at.offset));
    }

    // [RBX + offset], with a 32-bit offset.
    void memory(bool wide, u8 opcode, Reg reg, s32 offset) {
        rex(wide, reg, 0, rbx);
        byte(opcode);
        modrm(2, reg, rbx);
        u32_(static_cast<u32>(offset));
    }

    std::span<u8> buffer_;
    std::size_t used_ = 0;
    bool overflowed_ = false;
};

} // namespace x64
