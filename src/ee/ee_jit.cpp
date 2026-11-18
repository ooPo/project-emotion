#include "ee/ee_jit.h"

#include "ee/ee_fpu.h"

#include "ee/ee_decoder.h"
#include "ee/ee_exceptions.h"
#include "ee/ee_link.h"
#include "ee/x64_emitter.h"

#include <sys/mman.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstring>
#include <deque>
#include <format>
#include <new>
#include <optional>
#include <type_traits>
#include <utility>
#include <vector>

// libgcc's unwinder learns about generated code from these.
extern "C" void __register_frame(void* eh_frame);
extern "C" void __deregister_frame(void* eh_frame);

namespace {

using x64::Alu;
using x64::Cond;
using x64::Emitter;
using x64::Label;
using x64::Reg;
using x64::Shift;

constexpr std::size_t code_size = 64 * 1024 * 1024;
// The most one block can take, so a block is never cut short by the buffer filling up.
constexpr std::size_t largest_block_code = 64 * 1024;

constexpr u32 page_bits = 12;
constexpr u32 page_offset_mask = (1u << page_bits) - 1;
constexpr u32 words_per_page = Bus::page_size / 4;

// The interpreter skips a loop of nothing but NOPs, as long as this, when its branch is taken.
constexpr u32 longest_idle_loop = 64;

static_assert(std::is_standard_layout_v<EeState>);

constexpr s32 gpr_offset(u32 reg) {
    return static_cast<s32>(offsetof(EeState, gpr) + reg * sizeof(u128));
}
constexpr auto pc_offset = static_cast<s32>(offsetof(EeState, pc));
constexpr auto next_pc_offset = static_cast<s32>(offsetof(EeState, next_pc));
constexpr auto status_offset = static_cast<s32>(offsetof(EeState, cop0) + cop0::status * 4);
constexpr s32 fpr_offset(u32 reg) {
    return static_cast<s32>(offsetof(EeState, fpr) + reg * sizeof(u32));
}

// Blocks run inside the trampoline's frame: RBX holds the guest state, RBP the JIT, and R12 and
// R13 a branch's target across its delay slot, R14 the cycles already reported, and R15 the
// tables of fast pages. RSP stays put, this far below the frame's top.
constexpr u8 frame_size = 64;

constexpr s32 load_table_offset = static_cast<s32>(offsetof(EeJit::FastPages, load));
constexpr s32 store_table_offset = static_cast<s32>(offsetof(EeJit::FastPages, store));
constexpr auto fast_page_entries = static_cast<s32>(EeJit::fast_page_entries);
static_assert(sizeof(EeJit::FastPage) == 16 && offsetof(EeJit::FastPage, host) == 8);

constexpr Cond inverse(Cond cond) {
    return static_cast<Cond>(cond ^ 1);
}

// How a block treats each instruction.
enum class Kind {
    Native,      // Compiled to x86-64
    Branch,      // Compiled, with its delay slot, and ends the block
    Memory,      // A load or store, compiled with the interpreter behind it
    Checked,     // Compiled, with the interpreter behind it when it overflows or can't run
    Macro,       // A COP2 macro instruction, run by the vector units without the interpreter
    Fpu,         // An FPU instruction, called directly once COP1 is known to be usable
    Interpreted, // Handed to the interpreter
    Last,        // Handed to the interpreter, and ends the block, as it may change the flow
};

bool is_idle_loop_branch(EeInstruction in, u32 address) {
    const u32 target = address + 4 + (static_cast<u32>(in.signed_immediate()) << 2);
    return in.rs() == 0 && in.rt() == 0 && target <= address &&
           address - target <= longest_idle_loop;
}

Kind classify(EeOp op, EeInstruction in, u32 address) {
    switch (op) {
    case EeOp::Sll:
    case EeOp::Srl:
    case EeOp::Sra:
    case EeOp::Sllv:
    case EeOp::Srlv:
    case EeOp::Srav:
    case EeOp::Movz:
    case EeOp::Movn:
    case EeOp::Sync:
    case EeOp::Cache:
    case EeOp::Pref:
    case EeOp::Dsllv:
    case EeOp::Dsrlv:
    case EeOp::Dsrav:
    case EeOp::Addu:
    case EeOp::Subu:
    case EeOp::And:
    case EeOp::Or:
    case EeOp::Xor:
    case EeOp::Nor:
    case EeOp::Slt:
    case EeOp::Sltu:
    case EeOp::Daddu:
    case EeOp::Dsubu:
    case EeOp::Dsll:
    case EeOp::Dsrl:
    case EeOp::Dsra:
    case EeOp::Dsll32:
    case EeOp::Dsrl32:
    case EeOp::Dsra32:
    case EeOp::Addiu:
    case EeOp::Slti:
    case EeOp::Sltiu:
    case EeOp::Andi:
    case EeOp::Ori:
    case EeOp::Xori:
    case EeOp::Lui:
    case EeOp::Daddiu: return Kind::Native;

    case EeOp::Lb:
    case EeOp::Lbu:
    case EeOp::Lh:
    case EeOp::Lhu:
    case EeOp::Lw:
    case EeOp::Lwu:
    case EeOp::Ld:
    case EeOp::Lq:
    case EeOp::Sb:
    case EeOp::Sh:
    case EeOp::Sw:
    case EeOp::Sd:
    case EeOp::Sq:
    case EeOp::Lwc1:
    case EeOp::Swc1:
    case EeOp::Lqc2:
    case EeOp::Sqc2: return Kind::Memory;

    case EeOp::Addi:
    case EeOp::Mtc1:
    case EeOp::Mfc1: return Kind::Checked;

    // VCALLMS and VCALLMSR start VU0, which takes the time, so they go to the interpreter.
    case EeOp::Cop2Macro: return (in.raw & 0x3E) == 0x38 ? Kind::Interpreted : Kind::Macro;

    case EeOp::Beq:
        // The interpreter decides whether to skip an idle loop, so it takes those branches.
        return is_idle_loop_branch(in, address) ? Kind::Last : Kind::Branch;
    case EeOp::J:
    case EeOp::Jal:
    case EeOp::Jr:
    case EeOp::Jalr:
    case EeOp::Bne:
    case EeOp::Blez:
    case EeOp::Bgtz:
    case EeOp::Bltz:
    case EeOp::Bgez:
    case EeOp::Beql:
    case EeOp::Bnel:
    case EeOp::Blezl:
    case EeOp::Bgtzl:
    case EeOp::Bltzl:
    case EeOp::Bgezl:
    case EeOp::Bltzal:
    case EeOp::Bgezal:
    case EeOp::Bltzall:
    case EeOp::Bgezall: return Kind::Branch;

    // These can change the flow, the mode, the translation or the timer, so a block ends after
    // them and the next one starts from whatever they left.
    case EeOp::Syscall:
    case EeOp::Break:
    case EeOp::Mtc0:
    case EeOp::Bc0f:
    case EeOp::Bc0t:
    case EeOp::Bc0fl:
    case EeOp::Bc0tl:
    case EeOp::Bc1f:
    case EeOp::Bc1t:
    case EeOp::Bc1fl:
    case EeOp::Bc1tl:
    case EeOp::Bc2f:
    case EeOp::Bc2t:
    case EeOp::Bc2fl:
    case EeOp::Bc2tl:
    case EeOp::Tlbr:
    case EeOp::Tlbwi:
    case EeOp::Tlbwr:
    case EeOp::Eret:
    case EeOp::Ei:
    case EeOp::Di:
    case EeOp::Reserved:
    case EeOp::Unimplemented: return Kind::Last;

    default: return ee_fpu_function(op) != nullptr ? Kind::Fpu : Kind::Interpreted;
    }
}

EeJit::ChainTarget call_chain(EeJit* jit, EeState* state, u32 unreported, EeJit::ChainLink* link) {
    return jit->chain(*state, unreported, *link);
}

u64 call_interpreter(EeJit* jit, EeState* state, u64 raw_and_op, u32 address, u32 pending,
                     u32 left_and_delay) {
    jit->count_call(raw_and_op);
    return jit->run_in_interpreter(*state, raw_and_op, address, pending, left_and_delay) ? 1 : 0;
}

u64 call_macro(EeJit* jit, EeState* state, u64 raw_and_op, u32 address, u32 pending,
               u32 left_and_delay) {
    return jit->run_macro(*state, raw_and_op, address, pending, left_and_delay) ? 1 : 0;
}

u64 call_memory(EeJit* jit, EeState* state, u64 raw_and_op, u32 address, u32 pending,
                u32 left_and_delay) {
    return jit->run_memory_access(*state, raw_and_op, address, pending, left_and_delay) ? 1 : 0;
}

void call_timed_issue(EeJit* jit, EeState* state, const ee_timing::Decoded* decoded, u32 address,
                      u32 fetch) {
    jit->timed_issue(*state, *decoded, address, fetch);
}

u64 call_timed_next(EeJit* jit, EeState* state, const ee_timing::Decoded* decoded, u32 address,
                    u32 fetch) {
    return jit->timed_next(*state, *decoded, address, fetch) ? 1 : 0;
}

u64 call_timed_memory(EeJit* jit, EeState* state, const ee_timing::Decoded* decoded, u32 address,
                      u32 fetch, u32 data) {
    return jit->timed_memory(*state, *decoded, address, fetch, data) ? 1 : 0;
}

u64 call_timed_retire(EeJit* jit, EeState* state, u32 address, u32 flow, u32 taken) {
    return jit->timed_retire(*state, address, flow, taken) ? 1 : 0;
}

constexpr auto in_delay_slot_offset = static_cast<s32>(offsetof(EeState, in_delay_slot));

// Whether VU0 is running a microprogram, which a macro instruction must wait for.
u64 vu0_running(const VectorUnits* units) {
    return units->vu0_busy() ? 1 : 0;
}

constexpr u32 delay_flag = 1u << 8;

// Emits one block's instructions.
class BlockCompiler {
public:
    // `link_checks` are the routines an exit calls to go straight on, for a target always the
    // same and for one in R12.
    BlockCompiler(Emitter& emitter, const u8* exit, VectorUnits* vector_units,
                  std::deque<VuFields>& macro_fields, std::deque<EeJit::ChainLink>& chain_links,
                  std::array<const u8*, 2> link_checks)
        : e_{emitter}, exit_{exit}, vector_units_{vector_units}, macro_fields_{macro_fields},
          chain_links_{chain_links}, link_checks_{link_checks} {}

    // Charges by ee_timing.h: each instruction issues and retires through the interpreter's
    // timing, which spends its cycles, so the block counts none itself. Its code comes from
    // `physical`, through the instruction cache if `cached`.
    void use_timing(u32 virtual_start, u32 physical, bool cached,
                    std::deque<ee_timing::Decoded>& decoded) {
        timed_ = true;
        decoded_ = &decoded;
        virtual_start_ = virtual_start;
        physical_ = physical;
        cached_ = cached;
    }

    struct Item {
        EeInstruction in;
        EeOp op;
        Kind kind;
    };

    // Where a block linked from another goes in: past where it starts its count of reported
    // cycles, so that the cycles the last one left unreported carry over.
    std::size_t linked_entry() const { return linked_entry_; }

    bool timed_ = false;
    u32 virtual_start_ = 0;
    u32 physical_ = 0;
    bool cached_ = true;
    std::deque<ee_timing::Decoded>* decoded_ = nullptr;
    // A native instruction whose retiring waits to go with the next one's issue.
    bool retire_pending_ = false;

    void compile(u32 start, std::span<const Item> items) {
        const auto count = static_cast<u32>(items.size());
        e_.mov32(x64::r14, 0); // Nothing reported yet
        linked_entry_ = e_.size();

        for (u32 i = 0; i < count; ++i) {
            const Item& item = items[i];
            const u32 address = start + i * 4;
            if (!timed_) {
                ++counted_;
            }

            switch (item.kind) {
            case Kind::Native:
                timed_issue(item, address);
                native(item.op, item.in);
                if (timed_ && i + 1 < count &&
                    (items[i + 1].kind == Kind::Native || items[i + 1].kind == Kind::Branch)) {
                    retire_pending_ = true; // With the next one's issue
                } else {
                    timed_retire(address, ee_timing::Flow::Sequential, no_taken,
                                 Target::after(address));
                }
                break;
            case Kind::Memory: memory(item, address, count - i - 1, Target::after(address)); break;
            case Kind::Checked:
                checked(item, address, count - i - 1, Target::after(address));
                break;
            case Kind::Macro: macro(item, address, count - i - 1, Target::after(address)); break;
            case Kind::Fpu: fpu(item, address, count - i - 1, Target::after(address)); break;
            case Kind::Interpreted:
            case Kind::Last:
                interpreted(item, address, count - i - 1, Target::after(address));
                break;
            case Kind::Branch:
                branch(item, items[i + 1], address);
                finish_exits();
                return;
            }

            if (item.kind == Kind::Last) {
                // The interpreter left the state as it should be, so return without touching it.
                e_.mov32(x64::rax, 0);
                e_.jump_to(exit_);
                finish_exits();
                return;
            }
        }

        leave(Target::fixed(start + count * 4));
        finish_exits();
    }

private:
    // Where execution goes next: a known address, or one in R12.
    struct Target {
        bool dynamic;
        u32 address;

        static Target after(u32 address) { return {false, address + 4}; }
        static Target fixed(u32 address) { return {false, address}; }
        static Target in_r12() { return {true, 0}; }
    };

    // Sets PC and next PC as the interpreter has them while running an instruction, or once the
    // block is done.
    void store_pc(Target target) {
        if (target.dynamic) {
            e_.store32(pc_offset, x64::r12);
            e_.mov(false, x64::r13, x64::r12);
            e_.alu(false, Alu::add, x64::r13, 4);
            e_.store32(next_pc_offset, x64::r13);
        } else {
            e_.store32(pc_offset, target.address);
            e_.store32(next_pc_offset, target.address + 4);
        }
    }

    // Puts the cycles counted so far and not yet reported in `dst`. Whether the interpreter has
    // been called, and so how many it has been told of, can depend on the path taken, so R14
    // holds that at run time.
    void unreported(Reg dst) {
        e_.mov32(dst, counted_);
        e_.alu(false, Alu::sub, dst, x64::r14);
    }

    // Ends the block, and goes on to the next one if run() would: the chain helper reports the
    // cycles it hasn't yet, and hands back the next block's code and page tables, or nothing.
    // A conditional branch's two ways out each have a link of their own.
    void leave(Target target, std::optional<std::pair<u32, u32>> ways = std::nullopt) {
        if (ways) {
            e_.alu(false, Alu::cmp, x64::r12, static_cast<s32>(ways->first));
            const Label second = e_.jump(Cond::not_equal);
            leave(Target::fixed(ways->first));
            e_.bind(second);
            leave(Target::fixed(ways->second));
            return;
        }
        store_pc(target);
        EeJit::ChainLink& link = chain_links_.emplace_back();
        e_.mov64(x64::rcx, reinterpret_cast<u64>(&link));
        e_.mov32(x64::rdx, counted_);
        e_.call_near(link_checks_[target.dynamic ? 1 : 0]);
        e_.test(true, x64::rax, x64::rax);
        const Label unlinked = e_.jump(Cond::equal);
        e_.jump_to(x64::rax);
        e_.bind(unlinked);
        e_.mov(true, x64::rdi, x64::rbp);
        e_.mov(true, x64::rsi, x64::rbx);
        unreported(x64::rdx);
        e_.mov64(x64::rcx, reinterpret_cast<u64>(&link));
        e_.call(reinterpret_cast<const void*>(&call_chain));
        e_.test(true, x64::rax, x64::rax);
        const Label onward = e_.jump(Cond::not_equal);
        e_.jump_to(exit_); // Nothing left to report, as RAX says
        e_.bind(onward);
        e_.mov(true, x64::r15, x64::rdx);
        e_.jump_to(x64::rax);
    }

    // With timing, where an instruction is fetched from, as EeJit::timed_issue() takes it.
    u32 fetch_word(u32 address) const {
        return (physical_ + (address - virtual_start_)) | (cached_ ? 0x80000000u : 0);
    }

    static constexpr u32 no_taken = 2; // Leaves the timing's record of the last branch alone

    // With timing, issues a compiled instruction, retiring the one before first if it's
    // waiting to, and leaving the block before this one if it mustn't run yet.
    void timed_issue(const Item& item, u32 address) {
        if (!timed_) {
            return;
        }
        const ee_timing::Decoded& decoded = decoded_->emplace_back(ee_timing::decode(item.in.raw));
        e_.mov(true, x64::rdi, x64::rbp);
        e_.mov(true, x64::rsi, x64::rbx);
        e_.mov64(x64::rdx, reinterpret_cast<u64>(&decoded));
        e_.mov32(x64::rcx, address);
        e_.mov32(x64::r8, fetch_word(address));
        if (!retire_pending_) {
            e_.call(reinterpret_cast<const void*>(&call_timed_issue));
            return;
        }
        retire_pending_ = false;
        e_.call(reinterpret_cast<const void*>(&call_timed_next));
        e_.test(true, x64::rax, x64::rax);
        const Label go_on = e_.jump(Cond::not_equal);
        store_pc(Target::fixed(address));
        e_.mov32(x64::rax, 0);
        e_.jump_to(exit_);
        e_.bind(go_on);
    }

    // With timing, retires a compiled instruction, and leaves the block for run() with the PC
    // at `next` if the next instruction mustn't run yet. `taken` is in R8 when it's `in_r8`.
    static constexpr u32 in_r8 = 3;
    void timed_retire(u32 address, ee_timing::Flow flow, u32 taken, Target next) {
        if (!timed_) {
            return;
        }
        emit_timed_retire(address, flow, taken);
        const Label go_on = e_.jump(Cond::not_equal);
        store_pc(next);
        e_.mov32(x64::rax, 0);
        e_.jump_to(exit_);
        e_.bind(go_on);
    }
    // Calls the timing, leaving the flags set by whether the block may go on.
    void emit_timed_retire(u32 address, ee_timing::Flow flow, u32 taken) {
        if (taken != in_r8) {
            e_.mov32(x64::r8, taken);
        }
        e_.mov(true, x64::rdi, x64::rbp);
        e_.mov(true, x64::rsi, x64::rbx);
        e_.mov32(x64::rdx, address);
        e_.mov32(x64::rcx, static_cast<u32>(flow));
        e_.call(reinterpret_cast<const void*>(&call_timed_retire));
        e_.test(true, x64::rax, x64::rax);
    }

    void interpreted(const Item& item, u32 address, u32 left, Target running_pc,
                     bool in_delay_slot = false, const void* thunk = nullptr) {
        store_pc(running_pc);
        e_.mov(true, x64::rdi, x64::rbp);
        e_.mov(true, x64::rsi, x64::rbx);
        e_.mov64(x64::rdx, u64{item.in.raw} | (u64{static_cast<u16>(item.op)} << 32));
        e_.mov32(x64::rcx, address);
        if (timed_) {
            e_.mov32(x64::r8, fetch_word(address)); // In place of the cycles to report
        } else {
            unreported(x64::r8);
        }
        e_.mov32(x64::r9, left | (in_delay_slot ? delay_flag : 0));
        e_.call(thunk != nullptr ? thunk : reinterpret_cast<const void*>(&call_interpreter));
        e_.test(true, x64::rax, x64::rax);
        stops_.push_back(e_.jump(Cond::equal));
        e_.mov32(x64::r14, counted_);
    }

    // A load or store goes straight to host memory when its page is in the JIT's table of
    // pages known to be plain memory, and to the interpreter otherwise, which also adds pages
    // to the table. R15 points at the tables. The guest register may be a GPR, an FPU register or
    // one of VU0's, which need their coprocessor usable.
    void memory(const Item& item, u32 address, u32 left, Target running_pc,
                bool in_delay_slot = false) {
        const EeInstruction in = item.in;
        const u32 rs = in.rs();
        const u32 rt = in.rt();

        enum class Holder { gpr, fpr, vf };
        struct Access {
            bool store;
            u32 size;
            x64::Load load = x64::Load::u64;
            x64::Width width = x64::Width::b64;
            Holder holder = Holder::gpr;
            u32 usable = 0; // The Status bit the instruction's coprocessor needs
        };
        Access access{};
        switch (item.op) {
        case EeOp::Lb: access = {false, 1, x64::Load::s8}; break;
        case EeOp::Lbu: access = {false, 1, x64::Load::u8}; break;
        case EeOp::Lh: access = {false, 2, x64::Load::s16}; break;
        case EeOp::Lhu: access = {false, 2, x64::Load::u16}; break;
        case EeOp::Lw: access = {false, 4, x64::Load::s32}; break;
        case EeOp::Lwu: access = {false, 4, x64::Load::u32}; break;
        case EeOp::Ld: access = {false, 8, x64::Load::u64}; break;
        case EeOp::Lq: access = {false, 16}; break;
        case EeOp::Sb: access = {true, 1, {}, x64::Width::b8}; break;
        case EeOp::Sh: access = {true, 2, {}, x64::Width::b16}; break;
        case EeOp::Sw: access = {true, 4, {}, x64::Width::b32}; break;
        case EeOp::Sd: access = {true, 8, {}, x64::Width::b64}; break;
        case EeOp::Sq: access = {true, 16}; break;
        case EeOp::Lwc1:
            access = {false, 4, x64::Load::u32, {}, Holder::fpr, cop0::status_cu1};
            break;
        case EeOp::Swc1:
            access = {true, 4, {}, x64::Width::b32, Holder::fpr, cop0::status_cu1};
            break;
        case EeOp::Lqc2: access = {false, 16, {}, {}, Holder::vf, cop0::status_cu2}; break;
        default: access = {true, 16, {}, {}, Holder::vf, cop0::status_cu2}; break; // SQC2
        }

        // A load into R0, or VF00, still has to fault like one, so it's left to the interpreter.
        if (!access.store && rt == 0 && access.holder != Holder::fpr) {
            interpreted(item, address, left, running_pc, in_delay_slot);
            return;
        }
        if (access.holder == Holder::vf && vector_units_ == nullptr) {
            interpreted(item, address, left, running_pc, in_delay_slot);
            return;
        }

        const auto call_slow = reinterpret_cast<const void*>(&call_memory);
        std::vector<Label> slow;

        if (access.usable != 0) {
            e_.load32(x64::rcx, status_offset);
            e_.alu(false, Alu::and_, x64::rcx, static_cast<s32>(access.usable));
            slow.push_back(e_.jump(Cond::equal));
        }

        // Where the guest register lives: in the state, or for VU0, at an address RSI holds.
        if (access.holder == Holder::vf) {
            e_.mov64(x64::rsi,
                     reinterpret_cast<u64>(vector_units_->vu0().registers().vf[rt].data()));
        }
        const auto held = [&](s32 offset) {
            switch (access.holder) {
            case Holder::gpr: return x64::Mem{x64::rbx, gpr_offset(rt) + offset};
            case Holder::fpr: return x64::Mem{x64::rbx, fpr_offset(rt) + offset};
            default: return x64::Mem{x64::rsi, offset};
            }
        };

        // The address, in EAX.
        load32(x64::rax, rs);
        e_.alu(false, Alu::add, x64::rax, static_cast<s32>(in.signed_immediate()));
        if (access.size == 16) {
            e_.alu(false, Alu::and_, x64::rax, -16); // LQ and SQ ignore the low bits
        } else if (access.size > 1) {
            e_.mov(false, x64::rcx, x64::rax);
            e_.alu(false, Alu::and_, x64::rcx, static_cast<s32>(access.size - 1));
            slow.push_back(e_.jump(Cond::not_equal));
        }

        // The page's entry, at R15 + table + (page % entries) * 16, must name this page.
        const s32 table = access.store ? store_table_offset : load_table_offset;
        e_.mov(false, x64::rcx, x64::rax);
        e_.shift(false, Shift::shr, x64::rcx, static_cast<u8>(page_bits));
        e_.mov(false, x64::rdx, x64::rcx);
        e_.alu(false, Alu::and_, x64::rdx, fast_page_entries - 1);
        e_.shift(false, Shift::shl, x64::rdx, 4);
        e_.compare(x64::Mem{x64::r15, table, x64::rdx}, x64::rcx);
        slow.push_back(e_.jump(Cond::not_equal));
        if (timed_) {
            e_.load(x64::Load::u32, x64::r10, x64::Mem{x64::r15, table + 4, x64::rdx});
        }
        e_.load(x64::Load::u64, x64::rdx, x64::Mem{x64::r15, table + 8, x64::rdx});
        e_.alu(false, Alu::and_, x64::rax, static_cast<s32>(page_offset_mask));

        const auto at = [](s32 offset) { return x64::Mem{x64::rdx, offset, x64::rax}; };
        if (access.size == 16) {
            for (const s32 half : {0, 8}) {
                if (access.store) {
                    e_.load(x64::Load::u64, x64::rcx, held(half));
                    e_.store(x64::Width::b64, at(half), x64::rcx);
                } else {
                    e_.load(x64::Load::u64, x64::rcx, at(half));
                    e_.store(x64::Width::b64, held(half), x64::rcx);
                }
            }
        } else if (access.store) {
            e_.load(x64::Load::u64, x64::rcx, held(0));
            e_.store(access.width, at(0), x64::rcx);
        } else {
            e_.load(access.load, x64::rcx, at(0));
            e_.store(access.holder == Holder::fpr ? x64::Width::b32 : x64::Width::b64, held(0),
                     x64::rcx);
        }
        if (timed_) {
            // Its timing, after it: plain memory has nothing that depends on when. The physical
            // address goes in R9 with the frame's flag, and the flow in bits 29 and 30.
            e_.mov(false, x64::r9, x64::r10);
            e_.alu(false, Alu::or_, x64::r9, x64::rax);
            const auto flow = in_delay_slot ? ee_timing::Flow::Slot : ee_timing::Flow::Sequential;
            e_.alu(false, Alu::or_, x64::r9, static_cast<s32>(static_cast<u32>(flow) << 29));
            const ee_timing::Decoded& decoded =
                decoded_->emplace_back(ee_timing::decode(item.in.raw));
            e_.mov(true, x64::rdi, x64::rbp);
            e_.mov(true, x64::rsi, x64::rbx);
            e_.mov64(x64::rdx, reinterpret_cast<u64>(&decoded));
            e_.mov32(x64::rcx, address);
            e_.mov32(x64::r8, fetch_word(address));
            e_.call(reinterpret_cast<const void*>(&call_timed_memory));
            e_.test(true, x64::rax, x64::rax);
            const Label go_on = e_.jump(Cond::not_equal);
            store_pc(running_pc);
            e_.mov32(x64::rax, 0);
            e_.jump_to(exit_);
            e_.bind(go_on);
        }
        const Label done = e_.jump();

        for (const Label& label : slow) {
            e_.bind(label);
        }
        interpreted(item, address, left, running_pc, in_delay_slot, call_slow);
        e_.bind(done);
    }

    // A COP2 macro instruction. One that VU0's arithmetic runs is decoded now and called
    // directly: it neither faults nor depends on time, so nothing else needs doing. The rest, or
    // any while COP2 isn't usable, go through the vector units' own decoding.
    void macro(const Item& item, u32 address, u32 left, Target running_pc,
               bool in_delay_slot = false) {
        const auto call_slow = reinterpret_cast<const void*>(&call_macro);
        const VuUpperOp op = VectorUnits::decode_macro_arithmetic(item.in.raw);
        if (op.run == nullptr || vector_units_ == nullptr) {
            interpreted(item, address, left, running_pc, in_delay_slot, call_slow);
            return;
        }

        const VuFields& fields = macro_fields_.emplace_back(op.fields);
        e_.load32(x64::rcx, status_offset);
        e_.alu(false, Alu::and_, x64::rcx, static_cast<s32>(cop0::status_cu2));
        const Label unusable = e_.jump(Cond::equal);
        // While VU0 runs a microprogram, the instruction waits for it to end, as the interpreter
        // has it do, with the cycles before it spent first; calling the arithmetic straight away
        // read VU0's registers before the microprogram had written them.
        e_.mov64(x64::rdi, reinterpret_cast<u64>(vector_units_));
        e_.call(reinterpret_cast<const void*>(&vu0_running));
        e_.test(true, x64::rax, x64::rax);
        const Label running = e_.jump(Cond::not_equal);
        e_.mov64(x64::rdi, reinterpret_cast<u64>(&vector_units_->vu0()));
        e_.mov64(x64::rsi, reinterpret_cast<u64>(&fields));
        e_.call(reinterpret_cast<const void*>(op.run));
        const Label done = e_.jump();

        e_.bind(unusable);
        e_.bind(running);
        interpreted(item, address, left, running_pc, in_delay_slot, call_slow);
        e_.bind(done);
    }

    // An FPU instruction is a direct call, without the interpreter's decoding and dispatch, once
    // COP1 is known to be usable. It neither faults nor depends on time after that.
    void fpu(const Item& item, u32 address, u32 left, Target running_pc,
             bool in_delay_slot = false) {
        e_.load32(x64::rcx, status_offset);
        e_.alu(false, Alu::and_, x64::rcx, static_cast<s32>(cop0::status_cu1));
        const Label unusable = e_.jump(Cond::equal);
        e_.mov(true, x64::rdi, x64::rbx);
        e_.mov32(x64::rsi, item.in.raw);
        e_.call(reinterpret_cast<const void*>(ee_fpu_function(item.op)));
        const Label done = e_.jump();

        e_.bind(unusable);
        interpreted(item, address, left, running_pc, in_delay_slot);
        e_.bind(done);
    }

    // Native with a way out: an instruction that's usually simple, but may need the interpreter,
    // as when it overflows or its coprocessor isn't usable.
    void checked(const Item& item, u32 address, u32 left, Target running_pc,
                 bool in_delay_slot = false) {
        const EeInstruction in = item.in;
        std::vector<Label> slow;

        switch (item.op) {
        case EeOp::Addi:
            load32(x64::rax, in.rs());
            e_.alu(false, Alu::add, x64::rax, static_cast<s32>(in.signed_immediate()));
            slow.push_back(e_.jump(Cond::overflow));
            if (in.rt() != 0) {
                store_word(in.rt());
            }
            break;
        case EeOp::Mtc1:
            e_.load32(x64::rcx, status_offset);
            e_.alu(false, Alu::and_, x64::rcx, static_cast<s32>(cop0::status_cu1));
            slow.push_back(e_.jump(Cond::equal));
            load32(x64::rax, in.rt());
            e_.store32(fpr_offset(in.rd()), x64::rax);
            break;
        default: // MFC1
            e_.load32(x64::rcx, status_offset);
            e_.alu(false, Alu::and_, x64::rcx, static_cast<s32>(cop0::status_cu1));
            slow.push_back(e_.jump(Cond::equal));
            if (in.rt() != 0) {
                e_.load32(x64::rax, fpr_offset(in.rd()));
                store_word(in.rt());
            }
            break;
        }
        const Label done = e_.jump();

        for (const Label& label : slow) {
            e_.bind(label);
        }
        interpreted(item, address, left, running_pc, in_delay_slot);
        e_.bind(done);
    }

    void branch(const Item& item, const Item& delay, u32 address) {
        timed_issue(item, address);
        const EeInstruction in = item.in;
        const u32 link_value = address + 8;
        const u32 relative_target = address + 4 + (static_cast<u32>(in.signed_immediate()) << 2);

        std::optional<Cond> taken;
        bool likely = false;
        bool link_31 = false;
        Target target = Target::fixed(relative_target);

        switch (item.op) {
        case EeOp::J:
        case EeOp::Jal:
            target = Target::fixed(((address + 4) & 0xF0000000) | (in.target() << 2));
            link_31 = item.op == EeOp::Jal;
            break;
        case EeOp::Jr:
        case EeOp::Jalr:
            load32(x64::r12, in.rs());
            target = Target::in_r12();
            if (item.op == EeOp::Jalr && in.rd() != 0) {
                e_.store64(gpr_offset(in.rd()), static_cast<s32>(link_value));
            }
            break;
        case EeOp::Beq:
        case EeOp::Beql:
        case EeOp::Bne:
        case EeOp::Bnel:
            load64(x64::rax, in.rs());
            load64(x64::rcx, in.rt());
            e_.alu(true, Alu::cmp, x64::rax, x64::rcx);
            taken = item.op == EeOp::Beq || item.op == EeOp::Beql ? Cond::equal : Cond::not_equal;
            likely = item.op == EeOp::Beql || item.op == EeOp::Bnel;
            break;
        default:
            load64(x64::rax, in.rs());
            e_.test(true, x64::rax, x64::rax);
            switch (item.op) {
            case EeOp::Blez:
            case EeOp::Blezl: taken = Cond::less_equal; break;
            case EeOp::Bgtz:
            case EeOp::Bgtzl: taken = Cond::greater; break;
            case EeOp::Bltz:
            case EeOp::Bltzl:
            case EeOp::Bltzal:
            case EeOp::Bltzall: taken = Cond::less; break;
            default: taken = Cond::greater_equal; break;
            }
            likely = item.op == EeOp::Blezl || item.op == EeOp::Bgtzl || item.op == EeOp::Bltzl ||
                     item.op == EeOp::Bgezl || item.op == EeOp::Bltzall || item.op == EeOp::Bgezall;
            link_31 = item.op == EeOp::Bltzal || item.op == EeOp::Bgezal ||
                      item.op == EeOp::Bltzall || item.op == EeOp::Bgezall;
            break;
        }

        // A conditional branch picks its next PC now, since the delay slot may change what it
        // tested. Moves and stores leave the flags alone.
        std::optional<std::pair<u32, u32>> ways;
        u32 timed_taken = 1;
        if (taken && !likely) {
            ways = std::pair{relative_target, link_value};
            e_.mov32(x64::r12, link_value);
            e_.mov32(x64::r13, relative_target);
            e_.cmov(false, *taken, x64::r12, x64::r13);
            target = Target::in_r12();
            if (timed_) {
                // Whether it's taken, which the addresses can't tell when the target is the
                // word after the slot.
                e_.mov32(x64::r8, 0);
                e_.mov32(x64::rax, 1);
                e_.cmov(false, *taken, x64::r8, x64::rax);
                timed_taken = in_r8;
            }
        }
        if (link_31) {
            e_.store64(gpr_offset(31), static_cast<s32>(link_value));
        }

        std::optional<Label> not_taken;
        const u32 counted_at_branch = counted_;
        if (likely) {
            not_taken = e_.jump(inverse(*taken));
        }

        if (timed_) {
            // If the slot mustn't run yet, run() picks it up as the interpreter leaves it.
            emit_timed_retire(address, ee_timing::Flow::Branch, timed_taken);
            const Label go_on = e_.jump(Cond::not_equal);
            e_.store32(pc_offset, address + 4);
            if (target.dynamic) {
                e_.store32(next_pc_offset, x64::r12);
            } else {
                e_.store32(next_pc_offset, target.address);
            }
            e_.store8(in_delay_slot_offset, 1);
            e_.mov32(x64::rax, 0);
            e_.jump_to(exit_);
            e_.bind(go_on);
        }

        // The delay slot.
        if (!timed_) {
            ++counted_;
        }
        if (delay.kind == Kind::Native) {
            timed_issue(delay, address + 4);
            native(delay.op, delay.in);
            timed_retire(address + 4, ee_timing::Flow::Slot, no_taken, target);
        } else if (delay.kind == Kind::Memory) {
            memory(delay, address + 4, 0, target, true);
        } else if (delay.kind == Kind::Checked) {
            checked(delay, address + 4, 0, target, true);
        } else if (delay.kind == Kind::Macro) {
            macro(delay, address + 4, 0, target, true);
        } else if (delay.kind == Kind::Fpu) {
            fpu(delay, address + 4, 0, target, true);
        } else {
            interpreted(delay, address + 4, 0, target, true);
        }
        leave(target, ways);

        if (not_taken) {
            // A likely branch that isn't taken skips its delay slot.
            e_.bind(*not_taken);
            counted_ = counted_at_branch;
            timed_retire(address, ee_timing::Flow::Skipped, no_taken,
                         Target::fixed(address + 8));
            leave(Target::fixed(address + 8));
        }
    }

    // A block that stops early has already reported its cycles to the interpreter.
    void finish_exits() {
        if (stops_.empty()) {
            return;
        }
        for (const Label& stop : stops_) {
            e_.bind(stop);
        }
        e_.mov32(x64::rax, 0);
        e_.jump_to(exit_);
    }

    void load64(Reg dst, u32 reg) {
        if (reg == 0) {
            e_.mov32(dst, 0);
        } else {
            e_.load64(dst, gpr_offset(reg));
        }
    }
    void load32(Reg dst, u32 reg) {
        if (reg == 0) {
            e_.mov32(dst, 0);
        } else {
            e_.load32(dst, gpr_offset(reg));
        }
    }
    // Writes the low 32 bits of RAX, sign-extended, as the interpreter's write_word() does.
    void store_word(u32 reg) {
        e_.movsxd(x64::rax, x64::rax);
        e_.store64(gpr_offset(reg), x64::rax);
    }
    void store64(u32 reg) { e_.store64(gpr_offset(reg), x64::rax); }

    void shift_word(Shift op, u32 rd, u32 rt, u8 amount) {
        load32(x64::rax, rt);
        e_.shift(false, op, x64::rax, amount);
        store_word(rd);
    }
    void shift_word_variable(Shift op, u32 rd, u32 rt, u32 rs) {
        load32(x64::rcx, rs);
        load32(x64::rax, rt);
        e_.shift(false, op, x64::rax);
        store_word(rd);
    }
    void shift_doubleword(Shift op, u32 rd, u32 rt, u8 amount) {
        load64(x64::rax, rt);
        e_.shift(true, op, x64::rax, amount);
        store64(rd);
    }
    void shift_doubleword_variable(Shift op, u32 rd, u32 rt, u32 rs) {
        load32(x64::rcx, rs);
        load64(x64::rax, rt);
        e_.shift(true, op, x64::rax);
        store64(rd);
    }
    void arithmetic_word(Alu op, u32 rd, u32 rs, u32 rt) {
        load32(x64::rax, rs);
        load32(x64::rcx, rt);
        e_.alu(false, op, x64::rax, x64::rcx);
        store_word(rd);
    }
    void arithmetic_doubleword(Alu op, u32 rd, u32 rs, u32 rt) {
        load64(x64::rax, rs);
        load64(x64::rcx, rt);
        e_.alu(true, op, x64::rax, x64::rcx);
        store64(rd);
    }
    void set_if(Cond cond, u32 rd, u32 rs, u32 rt) {
        load64(x64::rax, rs);
        load64(x64::rcx, rt);
        e_.alu(true, Alu::cmp, x64::rax, x64::rcx);
        e_.set(cond, x64::rax);
        store64(rd);
    }
    void set_if_immediate(Cond cond, u32 rt, u32 rs, s32 immediate) {
        load64(x64::rax, rs);
        e_.alu(true, Alu::cmp, x64::rax, immediate);
        e_.set(cond, x64::rax);
        store64(rt);
    }
    void logic_immediate(Alu op, u32 rt, u32 rs, u32 immediate) {
        load64(x64::rax, rs);
        e_.alu(true, op, x64::rax, static_cast<s32>(immediate));
        store64(rt);
    }
    // Copies RS to RD if RT is zero, or isn't.
    void move_if(bool zero, u32 rd, u32 rs, u32 rt) {
        load64(x64::rcx, rt);
        e_.test(true, x64::rcx, x64::rcx);
        const Label skip = e_.jump(zero ? Cond::not_equal : Cond::equal);
        load64(x64::rax, rs);
        store64(rd);
        e_.bind(skip);
    }

    // The register an instruction writes, or none for one that only has other effects.
    static std::optional<u32> destination(EeOp op, EeInstruction in) {
        switch (op) {
        case EeOp::Sync:
        case EeOp::Cache:
        case EeOp::Pref: return std::nullopt;
        case EeOp::Addiu:
        case EeOp::Daddiu:
        case EeOp::Slti:
        case EeOp::Sltiu:
        case EeOp::Andi:
        case EeOp::Ori:
        case EeOp::Xori:
        case EeOp::Lui: return in.rt();
        default: return in.rd();
        }
    }

    void native(EeOp op, EeInstruction in) {
        const u32 rs = in.rs();
        const u32 rt = in.rt();
        const u32 rd = in.rd();
        const auto sa = static_cast<u8>(in.sa());
        const auto immediate = static_cast<s32>(in.signed_immediate());
        const u32 zero_extended = in.immediate();

        // A result for R0 is thrown away, and these have no other effect.
        if (destination(op, in) == 0u) {
            return;
        }

        switch (op) {
        case EeOp::Sll: shift_word(Shift::shl, rd, rt, sa); break;
        case EeOp::Srl: shift_word(Shift::shr, rd, rt, sa); break;
        case EeOp::Sra: shift_word(Shift::sar, rd, rt, sa); break;
        case EeOp::Sllv: shift_word_variable(Shift::shl, rd, rt, rs); break;
        case EeOp::Srlv: shift_word_variable(Shift::shr, rd, rt, rs); break;
        case EeOp::Srav: shift_word_variable(Shift::sar, rd, rt, rs); break;
        case EeOp::Dsll: shift_doubleword(Shift::shl, rd, rt, sa); break;
        case EeOp::Dsrl: shift_doubleword(Shift::shr, rd, rt, sa); break;
        case EeOp::Dsra: shift_doubleword(Shift::sar, rd, rt, sa); break;
        case EeOp::Dsll32: shift_doubleword(Shift::shl, rd, rt, static_cast<u8>(sa + 32)); break;
        case EeOp::Dsrl32: shift_doubleword(Shift::shr, rd, rt, static_cast<u8>(sa + 32)); break;
        case EeOp::Dsra32: shift_doubleword(Shift::sar, rd, rt, static_cast<u8>(sa + 32)); break;
        case EeOp::Dsllv: shift_doubleword_variable(Shift::shl, rd, rt, rs); break;
        case EeOp::Dsrlv: shift_doubleword_variable(Shift::shr, rd, rt, rs); break;
        case EeOp::Dsrav: shift_doubleword_variable(Shift::sar, rd, rt, rs); break;

        case EeOp::Movz: move_if(true, rd, rs, rt); break;
        case EeOp::Movn: move_if(false, rd, rs, rt); break;

        case EeOp::Addu: arithmetic_word(Alu::add, rd, rs, rt); break;
        case EeOp::Subu: arithmetic_word(Alu::sub, rd, rs, rt); break;
        case EeOp::Daddu: arithmetic_doubleword(Alu::add, rd, rs, rt); break;
        case EeOp::Dsubu: arithmetic_doubleword(Alu::sub, rd, rs, rt); break;
        case EeOp::And: arithmetic_doubleword(Alu::and_, rd, rs, rt); break;
        case EeOp::Or: arithmetic_doubleword(Alu::or_, rd, rs, rt); break;
        case EeOp::Xor: arithmetic_doubleword(Alu::xor_, rd, rs, rt); break;
        case EeOp::Nor:
            load64(x64::rax, rs);
            load64(x64::rcx, rt);
            e_.alu(true, Alu::or_, x64::rax, x64::rcx);
            e_.not_(true, x64::rax);
            store64(rd);
            break;
        case EeOp::Slt: set_if(Cond::less, rd, rs, rt); break;
        case EeOp::Sltu: set_if(Cond::below, rd, rs, rt); break;

        case EeOp::Addiu:
            load32(x64::rax, rs);
            e_.alu(false, Alu::add, x64::rax, immediate);
            store_word(rt);
            break;
        case EeOp::Daddiu:
            load64(x64::rax, rs);
            e_.alu(true, Alu::add, x64::rax, immediate);
            store64(rt);
            break;
        case EeOp::Slti: set_if_immediate(Cond::less, rt, rs, immediate); break;
        case EeOp::Sltiu: set_if_immediate(Cond::below, rt, rs, immediate); break;
        case EeOp::Andi: logic_immediate(Alu::and_, rt, rs, zero_extended); break;
        case EeOp::Ori: logic_immediate(Alu::or_, rt, rs, zero_extended); break;
        case EeOp::Xori: logic_immediate(Alu::xor_, rt, rs, zero_extended); break;
        case EeOp::Lui: e_.store64(gpr_offset(rt), static_cast<s32>(zero_extended << 16)); break;

        default: break;
        }
    }

    Emitter& e_;
    const u8* exit_;
    VectorUnits* vector_units_;
    std::deque<VuFields>& macro_fields_;
    std::deque<EeJit::ChainLink>& chain_links_;
    std::array<const u8*, 2> link_checks_;
    u32 counted_ = 0; // Instructions so far in the block
    std::size_t linked_entry_ = 0;
    std::vector<Label> stops_;
};

// Little-endian writers for the unwind tables.
void put(std::vector<u8>& out, u64 value, int bytes) {
    for (int i = 0; i < bytes; ++i) {
        out.push_back(static_cast<u8>(value >> (i * 8)));
    }
}
void put_uleb(std::vector<u8>& out, u32 value) {
    do {
        u8 byte = value & 0x7F;
        value >>= 7;
        if (value != 0) {
            byte |= 0x80;
        }
        out.push_back(byte);
    } while (value != 0);
}
void pad_record(std::vector<u8>& out, std::size_t start) {
    while ((out.size() - start) % 8 != 0) {
        out.push_back(0); // DW_CFA_nop
    }
    const auto length = static_cast<u32>(out.size() - start - 4);
    std::memcpy(out.data() + start, &length, sizeof(length));
}

} // namespace

EeJit::EeJit(Bus& bus, VectorUnits* vector_units)
    : bus_{bus}, vector_units_{vector_units}, interpreter_{bus, vector_units} {
    interpreter_.skip_poll_loops(true); // The JIT is the playable emulator's
    void* memory = mmap(nullptr, code_size, PROT_READ | PROT_WRITE | PROT_EXEC,
                        MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (memory == MAP_FAILED) {
        throw std::bad_alloc{};
    }
    code_ = {static_cast<u8*>(memory), code_size};

    write_trampoline();
    register_unwind_info();
    forget_recent();

    bus_.on_watched_write = [this](u32 address, unsigned bytes) { watched_write(address, bytes); };
}

EeJit::~EeJit() {
    bus_.on_watched_write = nullptr;
    for (const auto& [page, record] : code_pages_) {
        bus_.unwatch(page << page_bits);
    }
    __deregister_frame(unwind_info_.data());
    munmap(code_.data(), code_.size());
}

// The way in and out of blocks. It saves what the ABI asks a callee to keep, then jumps to the
// block, which jumps back to the exit with the cycles it hasn't reported in RAX.
void EeJit::write_trampoline() {
    Emitter e{code_};

    e.push(x64::rbx);
    e.push(x64::rbp);
    e.push(x64::r12);
    e.push(x64::r13);
    e.push(x64::r14);
    e.push(x64::r15);
    e.alu(true, Alu::sub, x64::rsp, 8); // Keeps calls from blocks 16-byte aligned
    e.mov(true, x64::rbx, x64::rdi);
    e.mov(true, x64::rbp, x64::rsi);
    e.mov(true, x64::r15, x64::rcx);
    e.jump_to(x64::rdx);

    const std::size_t exit = e.size();
    e.alu(true, Alu::add, x64::rsp, 8);
    e.pop(x64::r15);
    e.pop(x64::r14);
    e.pop(x64::r13);
    e.pop(x64::r12);
    e.pop(x64::rbp);
    e.pop(x64::rbx);
    e.ret();

    // The routines exits call to go straight on to the next block, written with AsmJit.
    const EeLinkCheck check{
        static_cast<s32>(offsetof(ChainLink, entry)),
        static_cast<s32>(offsetof(ChainLink, epoch)),
        static_cast<s32>(offsetof(ChainLink, length)),
        static_cast<s32>(offsetof(ChainLink, pc)),
        &link_epoch_,
        interpreter_.remaining_cycles_address(),
        &blocks_linked_,
        &instructions_in_blocks_,
        static_cast<s32>(offsetof(EeState, cop0) + cop0::count * sizeof(u32)),
        static_cast<s32>(offsetof(EeState, cop0) + cop0::compare * sizeof(u32)),
    };
    for (const bool dynamic : {false, true}) {
        link_checks_[dynamic ? 1 : 0] = e.here();
        e.append(assemble_link_check(e.here(), check, dynamic));
    }

    enter_ = reinterpret_cast<u64 (*)(EeState*, EeJit*, const u8*, FastPages*)>(code_.data());
    exit_ = code_.data() + exit;
    blocks_start_ = (e.size() + 15) & ~std::size_t{15};
    code_used_ = blocks_start_;
}

// Describes the frame every block runs in, so that an exception can unwind through a block, as
// one from a device or the end of a fiber may. One record covers every block, since they all
// leave RSP where the trampoline put it.
void EeJit::register_unwind_info() {
    std::vector<u8>& out = unwind_info_;

    const std::size_t cie = out.size();
    put(out, 0, 4); // Length, filled in later
    put(out, 0, 4); // CIE id
    out.push_back(1);
    out.insert(out.end(), {'z', 'R', 0});
    put_uleb(out, 1);    // Code alignment
    out.push_back(0x78); // Data alignment, -8
    put_uleb(out, 16);   // The return address is in "register" 16, RIP
    put_uleb(out, 1);    // Augmentation data length
    out.push_back(0);    // Addresses are absolute
    out.push_back(0x0C); // DW_CFA_def_cfa: RSP + frame_size
    put_uleb(out, 7);
    put_uleb(out, frame_size);
    // DW_CFA_offset for each saved register, in units of 8 below the CFA.
    // RIP, then RBX, RBP and R12 to R15, as the trampoline pushes them.
    constexpr std::array<std::pair<u8, u8>, 7> saved{
        {{16, 1}, {3, 2}, {6, 3}, {12, 4}, {13, 5}, {14, 6}, {15, 7}}};
    for (const auto& [dwarf, slot] : saved) {
        out.push_back(static_cast<u8>(0x80 | dwarf));
        put_uleb(out, slot);
    }
    pad_record(out, cie);

    const std::size_t fde = out.size();
    put(out, 0, 4);
    put(out, fde + 4 - cie, 4); // Back to the CIE
    put(out, reinterpret_cast<u64>(code_.data() + blocks_start_), 8);
    put(out, code_.size() - blocks_start_, 8);
    put_uleb(out, 0);
    pad_record(out, fde);

    put(out, 0, 4); // The end
    __register_frame(out.data());
}

void EeJit::forget_recent() {
    recent_.fill({});
}

void EeJit::forget_code() {
    macro_fields_.clear();
    timed_decoded_.clear();
    chain_links_.clear();
    clear_fast_pages();
    for (const auto& [page, record] : code_pages_) {
        bus_.unwatch(page << page_bits);
    }
    code_pages_.clear();
    blocks_.clear();
    code_used_ = blocks_start_;
    ++forgotten_;
    forget_recent();
}

void EeJit::forget_page(u32 page) {
    const auto found = code_pages_.find(page);
    if (found == code_pages_.end()) {
        return;
    }
    for (const u32 start : found->second.virtual_starts) {
        const auto block = blocks_.find(start);
        if (block != blocks_.end() && block->second->physical_start >> page_bits == page) {
            blocks_.erase(block);
        }
    }
    code_pages_.erase(found);
    bus_.unwatch(page << page_bits);
    ++forgotten_;
    forget_recent();
}

void EeJit::watched_write(u32 address, unsigned bytes) {
    const u32 page = address >> page_bits;
    const auto found = code_pages_.find(page);
    if (found == code_pages_.end()) {
        bus_.unwatch(address);
        return;
    }

    const u32 first = (address & page_offset_mask) / 4;
    const u32 last = ((address + bytes - 1) & page_offset_mask) / 4;
    for (u32 word = first; word <= last; ++word) {
        if (found->second.words[word]) {
            forget_page(page);
            return;
        }
    }
}

// What a virtual address's translation depends on, besides the TLB: the mode, as KSU, ERL and
// EXL, and the ASID. The interpreter keys its own cache of translations the same way.
u32 EeJit::translation_context(const EeState& state) {
    constexpr u32 mode_mask = 0x1F;
    constexpr u32 asid_mask = 0xFF;
    return (state.cop0[cop0::status] & mode_mask) << 8 | (state.cop0[cop0::entry_hi] & asid_mask);
}

void EeJit::check_link_epoch(const EeState& state) {
    const LinkKey key{translation_context(state), state.tlb_generation, forgotten_,
                      interpreter_.tracing() || interpreter_.has_breakpoint()};
    if (key != link_key_) {
        link_key_ = key;
        ++link_epoch_;
    }
}

bool EeJit::compare_due(const EeState& state, u32 length) const {
    // Count reaching Compare on any of the block's instructions, the last included, would
    // interrupt it before that instruction runs, as the interpreter takes it.
    const u32 ahead = state.cop0[cop0::compare] - state.cop0[cop0::count];
    return ahead - 1 < length;
}

const EeJit::Block* EeJit::find_block(EeState& state, bool may_compile) {
    const u32 pc = state.pc;
    const u32 context = translation_context(state);

    Recent& recent = recent_[(pc >> 2) % recent_blocks];
    if (recent.pc == pc && recent.context == context && recent.tlb == state.tlb_generation) {
        return recent.block->code != nullptr ? recent.block : nullptr;
    }

    const auto translation = interpreter_.fetch_translation(state, pc);
    if (!translation || translation->scratchpad) {
        return nullptr;
    }

    // The BIOS's ROM is taken to be cached however it's reached, as the interpreter takes it.
    const bool cached = translation->address >= 0x10000000 ||
                        translation->cache == EeCacheMode::Cached;
    const Block* block = nullptr;
    if (const auto found = blocks_.find(pc); found != blocks_.end() &&
                                             found->second->physical_start == translation->address &&
                                             found->second->cached == cached) {
        block = found->second.get();
    } else if (!may_compile) {
        return nullptr;
    } else {
        block = compile(pc, translation->address, cached);
        if (block == nullptr) {
            return nullptr;
        }
    }

    recent = {pc, block, context, state.tlb_generation};
    return block->code != nullptr ? block : nullptr;
}

const EeJit::Block* EeJit::compile(u32 virtual_start, u32 physical_start, bool cached) {
    if (bus_.host(physical_start) == nullptr) {
        return nullptr; // Code in a device, which runs in the interpreter.
    }
    if (code_.size() - code_used_ < largest_block_code) {
        forget_code();
    }
    std::unique_ptr<Block> block = build(virtual_start, physical_start, longest_block, cached);
    const Block* result = block.get();
    blocks_[virtual_start] = std::move(block);
    return result;
}

// A block from the same start that fits in `cycles`, or nothing if none can be made now.
// Running the slice's last few instructions as a short block, rather than one at a time in the
// interpreter, matters in one domain, where slices are short.
const EeJit::Block* EeJit::shorter_block(const Block& block, u64 cycles) {
    const u32 most = std::bit_floor(static_cast<u32>(std::min<u64>(cycles, longest_block / 2)));
    if (most == 0) {
        return nullptr;
    }
    std::unique_ptr<Block>& shorter = block.shorter[std::countr_zero(most)];
    if (!shorter) {
        // Making room would forget `block` itself, so the interpreter runs this one instead.
        if (code_.size() - code_used_ < largest_block_code) {
            return nullptr;
        }
        shorter = build(block.virtual_start, block.physical_start, most, block.cached);
    }
    return shorter->code != nullptr ? shorter.get() : nullptr;
}

std::unique_ptr<EeJit::Block> EeJit::build(u32 virtual_start, u32 physical_start, u32 most,
                                           bool cached) {
    const u8* host = bus_.host(physical_start);

    // Gather the block: up to a branch and its delay slot, an instruction that may change the
    // flow, the end of the page or the longest block.
    std::vector<BlockCompiler::Item> items;
    const u32 words_left = words_per_page - (physical_start & page_offset_mask) / 4;
    const auto fetch = [&](u32 index) {
        u32 raw;
        std::memcpy(&raw, host + index * 4, sizeof(raw));
        const EeInstruction in{raw};
        const EeOp op = decode_ee(in);
        Kind kind = classify(op, in, virtual_start + index * 4);
        // With timing, CACHE and the coprocessors go through the interpreter, which charges them;
        // integer instructions, branches and memory on the fast path are compiled.
        if (timed_ && (kind == Kind::Checked || kind == Kind::Macro || kind == Kind::Fpu ||
                       op == EeOp::Cache)) {
            kind = Kind::Interpreted;
        }
        return BlockCompiler::Item{in, op, kind};
    };

    End end = End::Longest;
    u16 end_op = 0;
    for (u32 i = 0; i < most && i < words_left; ++i) {
        const BlockCompiler::Item item = fetch(i);
        if (item.kind == Kind::Branch) {
            // The delay slot must be on the same page, within the length, and something a block
            // can run there.
            end = End::BranchAlone;
            end_op = static_cast<u16>(item.op);
            if (i + 1 < words_left && i + 1 < most) {
                const BlockCompiler::Item delay = fetch(i + 1);
                if (delay.kind == Kind::Native || delay.kind == Kind::Memory ||
                    delay.kind == Kind::Checked || delay.kind == Kind::Macro ||
                    delay.kind == Kind::Fpu || delay.kind == Kind::Interpreted) {
                    items.push_back(item);
                    items.push_back(delay);
                    end = End::Branch;
                }
            }
            break;
        }
        items.push_back(item);
        if (item.kind == Kind::Last) {
            end = End::Last;
            end_op = static_cast<u16>(item.op);
            break;
        }
        if (i + 1 == words_left) {
            end = End::Page;
        }
    }
    if (items.empty()) {
        end = End::Empty;
    }

    auto block = std::make_unique<Block>(
        Block{virtual_start, physical_start, static_cast<u32>(items.size()), nullptr});
    block->end = static_cast<u8>(end);
    block->end_op = end_op;
    block->cached = cached;

    if (!items.empty()) {
        Emitter emitter{code_.subspan(code_used_, largest_block_code)};
        BlockCompiler compiler{emitter,      exit_,         vector_units_,
                               macro_fields_, chain_links_, link_checks_};
        if (timed_) {
            compiler.use_timing(virtual_start, physical_start, cached, timed_decoded_);
        }
        compiler.compile(virtual_start, items);
        if (!emitter.overflowed()) {
            block->code = code_.data() + code_used_;
            block->linked = block->code + compiler.linked_entry();
            code_used_ = (code_used_ + emitter.size() + 15) & ~std::size_t{15};
        }
    }

    // Writes to the words it came from must forget it, even if it couldn't be compiled.
    if (bus_.writable(physical_start)) {
        const u32 page_number = physical_start >> page_bits;
        if (!code_pages_.contains(page_number)) {
            // Stores to the page must now go through the bus, which watches it.
            for (FastPagesFor& set : fast_pages_sets_) {
                set.pages->store.fill({});
            }
        }
        CodePage& page = code_pages_[page_number];
        const u32 first = (physical_start & page_offset_mask) / 4;
        for (u32 i = 0; i < std::max<u32>(1, block->length); ++i) {
            page.words[first + i] = true;
        }
        page.virtual_starts.push_back(virtual_start);
        bus_.watch(physical_start);
    }
    return block;
}

bool EeJit::run_in_interpreter(EeState& state, u64 raw_and_op, u32 address, u32 pending,
                               u32 left_and_delay) {
    if (timed_) {
        // `pending` is where it was fetched from; the timing spends its cycles.
        const auto raw = static_cast<u32>(raw_and_op);
        interpreter_.timed_issue(state, address, raw, pending & 0x7FFFFFFF,
                                 (pending & 0x80000000) != 0);
        const u32 expected_pc = state.pc;
        const u64 forgotten = forgotten_;
        const bool in_delay_slot = (left_and_delay & delay_flag) != 0;
        if (!interpreter_.execute_fetched(state, static_cast<EeOp>(raw_and_op >> 32),
                                          EeInstruction{raw}, address, in_delay_slot)) {
            return false;
        }
        const bool go_on = interpreter_.timed_retire_fetched(state, address, in_delay_slot);
        return go_on && state.pc == expected_pc && !state.in_delay_slot &&
               forgotten == forgotten_ && !interpreter_.poll_armed();
    }
    interpreter_.spend(state, pending);

    const u32 expected_pc = state.pc;
    const u64 forgotten = forgotten_;
    interpreter_.execute_fetched(state, static_cast<EeOp>(raw_and_op >> 32),
                                 EeInstruction{static_cast<u32>(raw_and_op)}, address,
                                 (left_and_delay & delay_flag) != 0);

    // The block carries on only if nothing changed under it.
    return state.pc == expected_pc && !state.in_delay_slot && forgotten == forgotten_ &&
           state.stall == 0 &&
           interpreter_.remaining_cycles() >= (left_and_delay & 0xFF) &&
           !ee_interrupt_pending(state) && !interpreter_.poll_armed();
}

bool EeJit::run_memory_access(EeState& state, u64 raw_and_op, u32 address, u32 pending,
                              u32 left_and_delay) {
    const EeInstruction in{static_cast<u32>(raw_and_op)};
    const auto op = static_cast<EeOp>(raw_and_op >> 32);
    ++slow_memory_[raw_and_op >> 32];
    const bool store =
        op == EeOp::Sb || op == EeOp::Sh || op == EeOp::Sw || op == EeOp::Sd || op == EeOp::Sq;
    const u32 target = state.gpr[in.rs()].words[0] + static_cast<u32>(in.signed_immediate());
    const u32 expected_pc = state.pc; // Anything else afterwards means it faulted

    const bool carry_on = run_in_interpreter(state, raw_and_op, address, pending, left_and_delay);
    if (state.pc == expected_pc) {
        remember_page(state, target, store);
    }
    return carry_on;
}

// Adds a page that an access just reached without a fault, if it's plain memory.
void EeJit::remember_page(EeState& state, u32 address, bool store) {
    const auto translation =
        interpreter_.data_translation(state, address, store ? EeAccess::Store : EeAccess::Load);
    if (!translation) {
        return;
    }

    const u32 frame = translation->address & ~page_offset_mask;
    u8* host = nullptr;
    if (translation->scratchpad) {
        host = state.scratchpad.data() + frame;
    } else {
        host = store ? bus_.host_for_write(frame) : bus_.host_for_read(frame);
    }
    // A load from uncached memory waits, which only the interpreter's path charges. Stores aren't
    // charged a wait untimed, so they keep the fast path wherever they go; with timing they're
    // charged too. With timing, an entry also holds its physical frame, with bit 31 set for
    // cached main memory, whose accesses go through the data cache.
    const bool cached = translation->cache == EeCacheMode::Cached;
    if (host != nullptr && ((store && !timed_) || translation->scratchpad || cached)) {
        const u32 page = address >> page_bits;
        const bool through_cache = !translation->scratchpad && cached && frame < 0x10000000;
        const u32 timing = frame | (through_cache ? 0x80000000u : 0);
        auto& table = store ? fast_pages_->store : fast_pages_->load;
        table[page % fast_page_entries] = {page, timed_ ? timing : 0, host};
    }
}

// Picks the tables for the current translation, taking over the least recently used set for a
// new one. Each set holds only while the translation it came from does.
void EeJit::choose_fast_pages(EeState& state) {
    const u32 context = translation_context(state);
    if (fast_pages_for_ != nullptr && fast_pages_for_->state == &state &&
        fast_pages_for_->context == context && fast_pages_for_->tlb == state.tlb_generation) {
        return;
    }
    ++fast_pages_uses_;

    FastPagesFor* chosen = &fast_pages_sets_[0];
    for (FastPagesFor& set : fast_pages_sets_) {
        if (set.state == &state && set.context == context) {
            chosen = &set;
            break;
        }
        if (set.last_used < chosen->last_used) {
            chosen = &set;
        }
    }

    if (chosen->state != &state || chosen->context != context ||
        chosen->tlb != state.tlb_generation) {
        chosen->pages->load.fill({});
        chosen->pages->store.fill({});
        chosen->state = &state;
        chosen->context = context;
        chosen->tlb = state.tlb_generation;
    }
    chosen->last_used = fast_pages_uses_;
    fast_pages_ = chosen->pages.get();
    fast_pages_for_ = chosen;
}

void EeJit::clear_fast_pages() {
    for (FastPagesFor& set : fast_pages_sets_) {
        set.pages->load.fill({});
        set.pages->store.fill({});
    }
}

bool EeJit::run_macro(EeState& state, u64 raw_and_op, u32 address, u32 pending,
                      u32 left_and_delay) {
    count_call(raw_and_op);
    if ((state.cop0[cop0::status] & cop0::status_cu2) == 0 || vector_units_ == nullptr) {
        return run_in_interpreter(state, raw_and_op, address, pending, left_and_delay);
    }

    // Arithmetic in VU0 neither faults nor depends on time, so it runs without the interpreter.
    interpreter_.spend(state, pending);
    if (!vector_units_->execute_macro(static_cast<u32>(raw_and_op))) {
        return run_in_interpreter(state, raw_and_op, address, 0, left_and_delay); // It faults
    }
    return interpreter_.remaining_cycles() >= (left_and_delay & 0xFF);
}

// The checks run() makes before entering a block, in the same order, so that a chained block
// runs exactly when run() would have run it. It never compiles: making room could reuse the
// memory the calling block is running from, so a block that isn't ready goes back to run().
EeJit::ChainTarget EeJit::chain(EeState& state, u32 unreported, ChainLink& link) {
    interpreter_.spend(state, unreported);
    if (interpreter_.remaining_cycles() == 0 || state.in_delay_slot ||
        ee_interrupt_pending(state) || interpreter_.tracing() || interpreter_.poll_armed()) {
        return {nullptr, nullptr};
    }

    const u32 context = translation_context(state);
    const Block* block = nullptr;
    if (link.pc == state.pc && link.forgotten == forgotten_ && link.context == context &&
        link.tlb == state.tlb_generation) {
        block = link.block;
    } else {
        block = find_block(state, false);
        if (block == nullptr) {
            return {nullptr, nullptr};
        }
        link = {state.pc, context, state.tlb_generation, forgotten_, block};
    }

    if (block->length > interpreter_.remaining_cycles()) {
        block = shorter_block(*block, interpreter_.remaining_cycles());
        if (block == nullptr) {
            return {nullptr, nullptr};
        }
    }
    if (compare_due(state, block->length) ||
        interpreter_.breakpoint_between(block->virtual_start,
                                        block->virtual_start + block->length * 4)) {
        return {nullptr, nullptr};
    }

    ++blocks_run_;
    ++blocks_chained_;
    instructions_in_blocks_ += block->length;
    count_end(*block);
    choose_fast_pages(state);
    check_link_epoch(state);
    if (!timed_ && !link_key_.unlinked && block == link.block && block->linked != nullptr) {
        link.entry = block->linked;
        link.epoch = link_epoch_;
        link.length = block->length;
    }
    return {block->code, fast_pages_};
}

EeJit::Fallback EeJit::fallback_reason(const EeState& state, const Block* block,
                                       bool cut_short) const {
    if (state.in_delay_slot) {
        return Fallback::DelaySlot;
    }
    if (ee_interrupt_pending(state)) {
        return Fallback::Interrupt;
    }
    if (interpreter_.poll_armed()) {
        return Fallback::PollLoop;
    }
    if (interpreter_.tracing()) {
        return Fallback::Other;
    }
    if (cut_short) {
        return Fallback::SliceEnd; // A block, but none short enough for what's left of the slice
    }
    if (block == nullptr) {
        return Fallback::NoBlock;
    }
    if (block->length > interpreter_.remaining_cycles()) {
        return Fallback::SliceEnd;
    }
    return compare_due(state, block->length) ? Fallback::Compare : Fallback::Other;
}

EeEngine::Counts EeJit::counts() const {
    Counts counts = {
        {"blocks run", blocks_run_ + blocks_linked_},
        {"of them chained from the last", blocks_chained_},
        {"of them linked straight on", blocks_linked_},
        {"instructions in blocks", instructions_in_blocks_},
        {"interpreted in a delay slot", fallbacks_[0]},
        {"interpreted for an interrupt", fallbacks_[1]},
        {"interpreted in a poll loop", fallbacks_[2]},
        {"interpreted without a block", fallbacks_[3]},
        {"interpreted at a slice's end", fallbacks_[4]},
        {"interpreted for Compare", fallbacks_[5]},
        {"interpreted otherwise", fallbacks_[6]},
    };
    for (const auto& count : interpreter_.counts()) {
        counts.push_back(count);
    }
    count_names_.clear();
    for (std::size_t op = 0; op < op_count; ++op) {
        const std::string_view name = ee_op_name(static_cast<EeOp>(op));
        if (called_[op] != 0) {
            counts.emplace_back(count_names_.emplace_back(std::format("called from a block: {}", name)),
                                called_[op]);
        }
        if (slow_memory_[op] != 0) {
            counts.emplace_back(count_names_.emplace_back(std::format("slow memory access: {}", name)),
                                slow_memory_[op]);
        }
    }
    constexpr std::array<std::string_view, 6> end_names = {
        "blocks ended by a branch",       "blocks ended before a delay slot",
        "blocks ended by an instruction", "blocks ended by a page",
        "blocks ended by their length",   "blocks with nothing to run"};
    for (std::size_t i = 0; i < ends_.size(); ++i) {
        counts.emplace_back(end_names[i], ends_[i]);
    }
    for (std::size_t op = 0; op < op_count; ++op) {
        if (ended_by_[op] != 0) {
            counts.emplace_back(count_names_.emplace_back(std::format(
                                    "blocks ended at {}", ee_op_name(static_cast<EeOp>(op)))),
                                ended_by_[op]);
        }
    }
    return counts;
}

u64 EeJit::run(EeState& state, u64 max_cycles) {
    interpreter_.set_remaining_cycles(max_cycles);
    if (interpreter_.start_run(state)) {
        return interpreter_.take_elapsed_cycles();
    }

    while (interpreter_.remaining_cycles() > 0) {
        if (state.stall != 0) {
            interpreter_.spend_stall(state);
            continue;
        }
        const Block* block = nullptr;
        // The interpreter finishes a poll loop it found, since only it skips them.
        if (!state.in_delay_slot && !ee_interrupt_pending(state) && !interpreter_.tracing() &&
            !interpreter_.poll_armed()) {
            block = find_block(state);
        }

        bool cut_short = false;
        if (block != nullptr && block->length > interpreter_.remaining_cycles()) {
            block = shorter_block(*block, interpreter_.remaining_cycles());
            cut_short = block == nullptr;
        }
        if (block == nullptr || block->length > interpreter_.remaining_cycles() ||
            compare_due(state, block->length) ||
            interpreter_.breakpoint_between(block->virtual_start,
                                            block->virtual_start + block->length * 4)) {
            ++fallbacks_[static_cast<std::size_t>(fallback_reason(state, block, cut_short))];
            interpreter_.step_counted(state);
            continue;
        }

        ++blocks_run_;
        instructions_in_blocks_ += block->length;
        count_end(*block);
        choose_fast_pages(state);
        check_link_epoch(state);
        const u64 unsynced = enter_(&state, this, block->code, fast_pages_);
        interpreter_.spend(state, static_cast<u32>(unsynced));
    }
    return interpreter_.take_elapsed_cycles();
}
