#include "ee/ee_link.h"

#include <asmjit/x86.h>

#include <stdexcept>

namespace {

using namespace asmjit;
using namespace asmjit::x86;

// Notes any instruction AsmJit can't encode, which it would otherwise skip.
struct Failed : ErrorHandler {
    bool failed = false;
    void handleError(Error, const char*, BaseEmitter*) override { failed = true; }
};

// The link check (ee_link.h), into `a`.
void link_check(Assembler& a, const EeLinkCheck& check, bool dynamic) {
    const Label fail = a.newLabel();

    // Whether the link holds.
    a.mov(rax, qword_ptr(rcx, check.entry_offset));
    a.test(rax, rax);
    a.jz(fail);
    if (dynamic) {
        a.cmp(r12d, dword_ptr(rcx, check.pc_offset));
        a.jne(fail);
    }
    a.mov(rsi, Imm(reinterpret_cast<std::uint64_t>(check.epoch)));
    a.mov(rsi, qword_ptr(rsi));
    a.cmp(rsi, qword_ptr(rcx, check.epoch_offset));
    a.jne(fail);

    // The cycles carried, unreported, and the next block's: Count mustn't reach Compare on any
    // of them, which would interrupt the block before that instruction, and the run must have
    // them all.
    a.sub(edx, r14d);
    a.mov(esi, dword_ptr(rcx, check.cycles_offset));
    a.add(esi, edx);
    a.mov(edi, dword_ptr(rbx, check.compare_offset));
    a.sub(edi, dword_ptr(rbx, check.count_offset));
    a.sub(edi, 1);
    a.cmp(edi, esi);
    a.jb(fail);
    a.mov(rdi, Imm(reinterpret_cast<std::uint64_t>(check.remaining)));
    a.cmp(rsi, qword_ptr(rdi));
    a.ja(fail);

    // Going on: the next block counts on from what this one left unreported, which is R14
    // minus what this one counted, so R14 becomes minus the cycles carried.
    a.mov(r14d, edx);
    a.neg(r14d);
    a.mov(rdi, Imm(reinterpret_cast<std::uint64_t>(check.linked)));
    a.inc(qword_ptr(rdi));
    a.mov(edx, dword_ptr(rcx, check.length_offset));
    a.mov(rdi, Imm(reinterpret_cast<std::uint64_t>(check.instructions)));
    a.add(qword_ptr(rdi), rdx);
    a.ret();

    a.bind(fail);
    a.xor_(eax, eax);
    a.ret();

}

} // namespace

EeRoutines assemble_ee_routines_x64(std::span<u8> into, const EeLinkCheck& check, u32 frame_bytes,
                                    const void* chain) {
    CodeHolder code;
    code.init(Environment{Arch::kX64}, reinterpret_cast<std::uint64_t>(into.data()));
    Failed failed;
    code.setErrorHandler(&failed);
    Assembler a{&code};
    EeRoutines at{};

    // In: the state, the JIT, the block and the fast-page tables, as EeJit's enter_ takes them.
    at.enter = a.offset();
    for (const Gp& saved : {rbx, rbp, r12, r13, r14, r15}) {
        a.push(saved);
    }
    // Keeps calls from blocks 16-byte aligned, below the room blocks use.
    a.sub(rsp, Imm(8 + frame_bytes));
    a.mov(rbx, rdi);
    a.mov(rbp, rsi);
    a.mov(r15, rcx);
    a.jmp(rdx);

    at.exit = a.offset();
    a.add(rsp, Imm(8 + frame_bytes));
    for (const Gp& saved : {r15, r14, r13, r12, rbp, rbx}) {
        a.pop(saved);
    }
    a.ret();

    for (const bool dynamic : {false, true}) {
        at.link_checks[dynamic ? 1 : 0] = a.offset();
        link_check(a, check, dynamic);
    }

    // Where an exit goes when its link doesn't hold, with the link in RCX and the cycles counted
    // in EDX: through chain(), or back to the run.
    at.unlinked = a.offset();
    const Label onward = a.newLabel();
    a.mov(rdi, rbp);
    a.mov(rsi, rbx);
    a.sub(edx, r14d);
    a.mov(rax, Imm(reinterpret_cast<std::uint64_t>(chain)));
    a.call(rax);
    a.test(rax, rax);
    a.jnz(onward);
    a.jmp(Imm(reinterpret_cast<std::uint64_t>(into.data() + at.exit))); // Nothing left to report
    a.bind(onward);
    a.mov(r15, rdx);
    a.jmp(rax);

    if (failed.failed || code.flatten() != kErrorOk || code.resolveUnresolvedLinks() != kErrorOk ||
        code.relocateToBase(reinterpret_cast<std::uint64_t>(into.data())) != kErrorOk ||
        code.codeSize() > into.size()) {
        throw std::runtime_error{"AsmJit couldn't assemble the EE JIT's routines"};
    }
    code.copyFlattenedData(into.data(), code.codeSize());
    at.size = code.codeSize();
    return at;
}
