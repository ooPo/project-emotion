#include "ee/ee_link.h"
#include "jit/ir_a64.h"

#include <asmjit/a64.h>

#include <stdexcept>

// The EE JIT's routines for AArch64, as ee_link.cpp's for x86-64, with ir_a64.h's registers.
namespace {

using namespace asmjit;
using namespace asmjit::a64;

const Gp state = x(ir::a64_reg::state);
const Gp jit = x(ir::a64_reg::jit);
const Gp target = x(ir::a64_reg::target);
const Gp reported = w(ir::a64_reg::reported);
const Gp pages = x(ir::a64_reg::pages);
const Gp link_reg = x(ir::a64_reg::link);
const Gp counted = w(ir::a64_reg::counted);

void move_imm(Assembler& a, const Gp& dst, u64 value) {
    if (value == 0) {
        a.mov(dst, xzr);
        return;
    }
    bool first = true;
    for (u32 shift = 0; shift < 64; shift += 16) {
        const u64 chunk = (value >> shift) & 0xFFFF;
        if (chunk == 0) {
            continue;
        }
        if (first) {
            a.movz(dst, Imm(chunk), Imm(shift));
        } else {
            a.movk(dst, Imm(chunk), Imm(shift));
        }
        first = false;
    }
}

// The link check (ee_link.h), with the link in X9, the cycles counted in W10 and a dynamic
// target in X21. It returns the way in in X0, or zero, and uses X10 to X13.
void link_check(Assembler& a, const EeLinkCheck& check, bool dynamic) {
    const Label fail = a.newLabel();

    // Whether the link holds.
    a.ldr(x0, ptr(link_reg, check.entry_offset));
    a.cbz(x0, fail);
    if (dynamic) {
        a.ldr(w11, ptr(link_reg, check.pc_offset));
        a.cmp(target.w(), w11);
        a.b_ne(fail);
    }
    move_imm(a, x11, reinterpret_cast<u64>(check.epoch));
    a.ldr(x11, ptr(x11));
    a.ldr(x12, ptr(link_reg, check.epoch_offset));
    a.cmp(x11, x12);
    a.b_ne(fail);

    // The cycles carried, and the next block's: Count mustn't reach Compare on them, and the run
    // must have them all.
    a.sub(counted, counted, reported);
    a.ldr(w11, ptr(link_reg, check.cycles_offset));
    a.add(w11, w11, counted);
    a.ldr(w12, ptr(state, check.compare_offset));
    a.ldr(w13, ptr(state, check.count_offset));
    a.sub(w12, w12, w13);
    a.sub(w12, w12, Imm(1));
    a.cmp(w12, w11);
    a.b_lo(fail);
    move_imm(a, x13, reinterpret_cast<u64>(check.remaining));
    a.ldr(x13, ptr(x13));
    a.cmp(x11, x13);
    a.b_hi(fail);

    // Going on: the cycles reported become minus those carried.
    a.neg(reported, counted);
    move_imm(a, x13, reinterpret_cast<u64>(check.linked));
    a.ldr(x12, ptr(x13));
    a.add(x12, x12, Imm(1));
    a.str(x12, ptr(x13));
    a.ldr(w12, ptr(link_reg, check.length_offset));
    move_imm(a, x13, reinterpret_cast<u64>(check.instructions));
    a.ldr(x11, ptr(x13));
    a.add(x11, x11, x12);
    a.str(x11, ptr(x13));
    a.ret(x30);

    a.bind(fail);
    a.mov(x0, xzr);
    a.ret(x30);
}

// Notes any instruction AsmJit can't encode, which it would otherwise skip.
struct Failed : ErrorHandler {
    bool failed = false;
    void handleError(Error, const char*, BaseEmitter*) override { failed = true; }
};

} // namespace

EeRoutines assemble_ee_routines_a64(std::span<u8> into, const EeLinkCheck& check, u32 frame_bytes,
                                    const void* chain) {
    CodeHolder code;
    code.init(Environment{Arch::kAArch64}, reinterpret_cast<std::uint64_t>(into.data()));
    Failed failed;
    code.setErrorHandler(&failed);
    Assembler a{&code};
    EeRoutines at{};
    // The room blocks use, with the counted cycles' slot, kept 16-byte aligned.
    const u32 room = (frame_bytes + 8 + 15) & ~15u;

    // In: the state, the JIT, the block and the fast-page tables, in X0 to X3.
    at.enter = a.offset();
    a.stp(x29, x30, ptr_pre(sp, -64));
    a.stp(x19, x20, ptr(sp, 16));
    a.stp(x21, x22, ptr(sp, 32));
    a.stp(x23, x24, ptr(sp, 48));
    a.sub(sp, sp, Imm(room));
    a.mov(state, x0);
    a.mov(jit, x1);
    a.mov(pages, x3);
    a.br(x2);

    // Out, with the cycles left unreported in X0.
    at.exit = a.offset();
    a.add(sp, sp, Imm(room));
    a.ldp(x23, x24, ptr(sp, 48));
    a.ldp(x21, x22, ptr(sp, 32));
    a.ldp(x19, x20, ptr(sp, 16));
    a.ldp(x29, x30, ptr_post(sp, 64));
    a.ret(x30);

    for (const bool dynamic : {false, true}) {
        at.link_checks[dynamic ? 1 : 0] = a.offset();
        link_check(a, check, dynamic);
    }

    // Where an exit goes when its link doesn't hold, with the link in X9 and the cycles counted
    // in W10: through chain(), which returns the next block and its tables in X0 and X1, or back
    // to the run.
    at.unlinked = a.offset();
    const Label onward = a.newLabel();
    a.mov(x0, jit);
    a.mov(x1, state);
    a.sub(w2, counted, reported);
    a.mov(x3, link_reg);
    move_imm(a, x16, reinterpret_cast<u64>(chain));
    a.blr(x16);
    a.cbnz(x0, onward);
    move_imm(a, x16, reinterpret_cast<u64>(into.data() + at.exit));
    a.br(x16); // Nothing left to report, as X0 says
    a.bind(onward);
    a.mov(pages, x1);
    a.br(x0);

    if (failed.failed || code.flatten() != kErrorOk || code.resolveUnresolvedLinks() != kErrorOk ||
        code.relocateToBase(reinterpret_cast<std::uint64_t>(into.data())) != kErrorOk ||
        code.codeSize() > into.size()) {
        throw std::runtime_error{"AsmJit couldn't assemble the EE JIT's AArch64 routines"};
    }
    code.copyFlattenedData(into.data(), code.codeSize());
    at.size = code.codeSize();
    return at;
}
