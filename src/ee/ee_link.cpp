#include "ee/ee_link.h"

#include <asmjit/x86.h>

#include <stdexcept>

// The first code written with AsmJit, as a trial of it beside the JIT's own emitter.
std::vector<u8> assemble_link_check(const u8* at, const EeLinkCheck& check, bool dynamic) {
    using namespace asmjit;
    using namespace asmjit::x86;

    CodeHolder code;
    code.init(Environment::host(), reinterpret_cast<std::uint64_t>(at));
    Assembler a{&code};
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

    if (code.flatten() != kErrorOk || code.resolveUnresolvedLinks() != kErrorOk ||
        code.relocateToBase(reinterpret_cast<std::uint64_t>(at)) != kErrorOk) {
        throw std::runtime_error{"AsmJit couldn't assemble the link check"};
    }
    std::vector<u8> bytes(code.codeSize());
    code.copyFlattenedData(bytes.data(), bytes.size());
    return bytes;
}
