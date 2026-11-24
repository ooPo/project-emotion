#include "ee/ee_jit.h"

#include "common/perf_map.h"
#include "common/x64_emitter.h"
#include "ee/ee_fpu.h"

#include "ee/ee_decoder.h"
#include "ee/ee_exceptions.h"
#include "ee/ee_link.h"
#include "jit/ir.h"
#include "jit/ir_x64.h"

#include <sys/mman.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdlib>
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

// Room for the heaviest scenes' code, shorter copies and all. At 64 MB, Shadow of the Colossus's
// and Gran Turismo 4's filled it every few seconds, and everything was compiled again; only the
// pages written to take memory.
constexpr std::size_t code_size = 256 * 1024 * 1024;
// The most one block can take, so a block is never cut short by the buffer filling up.
constexpr std::size_t largest_block_code = 64 * 1024;

constexpr u32 page_bits = EeInterpreter::page_bits;
constexpr u32 page_offset_mask = (1u << page_bits) - 1;
constexpr u32 words_per_page = Bus::page_size / 4;

constexpr u32 longest_idle_loop = EeInterpreter::longest_idle_loop;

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
constexpr auto cycles_offset = static_cast<s32>(offsetof(EeState, cycles));
constexpr auto stall_offset = static_cast<s32>(offsetof(EeState, stall));
constexpr s32 hi_offset(u32 lane) {
    return static_cast<s32>(offsetof(EeState, hi) + lane * sizeof(u64));
}
constexpr s32 lo_offset(u32 lane) {
    return static_cast<s32>(offsetof(EeState, lo) + lane * sizeof(u64));
}
constexpr auto hilo_ready_offset =
    static_cast<s32>(offsetof(EeState, timing) + offsetof(ee_timing::State, ready) +
                     ee_timing::hilo_register * sizeof(u64));
constexpr s32 multiplier_free_offset(u32 pipe) {
    return static_cast<s32>(offsetof(EeState, timing) +
                            offsetof(ee_timing::State, multiplier_free) + pipe * sizeof(u64));
}

// Blocks run inside the trampoline's frame: RBX holds the guest state, RBP the JIT, and R12 and
// R13 a branch's target across its delay slot, R14 the cycles already reported, and R15 the
// tables of fast pages. RSP stays put, this far below the frame's top, with the IR back end's
// spill slots at its bottom.
constexpr u8 frame_size = 64 + ir::spill_slots * 8;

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
    case EeOp::Mfc1:
    // Compiled while HI, LO and the multiplier are ready, as they usually are; the interpreter
    // takes the wait otherwise.
    case EeOp::Mult:
    case EeOp::Multu:
    case EeOp::Mult1:
    case EeOp::Multu1:
    case EeOp::Mfhi:
    case EeOp::Mflo:
    case EeOp::Mthi:
    case EeOp::Mtlo: return Kind::Checked;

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

// Whether VU0 is running a microprogram, which a macro instruction must wait for.
u64 vu0_running(const VectorUnits* units) {
    return units->vu0_busy() ? 1 : 0;
}

constexpr u32 delay_flag = 1u << 8;

class IrBuilder;

// Emits one block's instructions.
class BlockCompiler {
public:
    friend class IrBuilder;
    // `link_checks` are the routines an exit calls to go straight on, for a target always the
    // same and for one in R12.
    BlockCompiler(Emitter& emitter, const u8* exit, VectorUnits* vector_units,
                  std::deque<VuFields>& macro_fields, std::deque<EeJit::ChainLink>& chain_links,
                  std::array<const u8*, 2> link_checks)
        : e_{emitter}, exit_{exit}, vector_units_{vector_units}, macro_fields_{macro_fields},
          chain_links_{chain_links}, link_checks_{link_checks} {}

    struct Item {
        EeInstruction in;
        EeOp op;
        Kind kind;
    };

    // Where a block linked from another goes in: past where it starts its count of reported
    // cycles, so that the cycles the last one left unreported carry over.
    std::size_t linked_entry() const { return linked_entry_; }

    // What a block's instructions cost, worked out before it's compiled: the cycles through each,
    // and what leaving it costs more by a taken branch or jump, or by a branch-likely that skips
    // its delay slot. With a branch at the end, the costs at most come to 255 cycles.
    struct Costs {
        std::vector<u32> through;
        u32 taken = 0;
        u32 skipped = 0;
        u32 most() const { return through.back() + std::max(taken, skipped); }
    };

    void compile(u32 start, std::span<const Item> items, const Costs& costs) {
        const auto count = static_cast<u32>(items.size());
        costs_ = &costs;
        e_.mov32(x64::r14, 0); // Nothing reported yet
        linked_entry_ = e_.size();

        for (u32 i = 0; i < count; ++i) {
            const Item& item = items[i];
            const u32 address = start + i * 4;
            counted_ = costs.through[i];
            // The cycles the block has to run after this one, which a call out checks are there.
            const u32 left = costs.most() - counted_;

            switch (item.kind) {
            case Kind::Native: native(item.op, item.in); break;
            case Kind::Memory: memory(item, address, left, Target::after(address)); break;
            case Kind::Checked: checked(item, address, left, Target::after(address)); break;
            case Kind::Macro: macro(item, address, left, Target::after(address)); break;
            case Kind::Fpu: fpu(item, address, left, Target::after(address)); break;
            case Kind::Interpreted:
            case Kind::Last: interpreted(item, address, left, Target::after(address)); break;
            case Kind::Branch:
                branch(item, items[i + 1], address, costs.through[i + 1]);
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
    // The first way is the branch taken, which costs `taken` more.
    void leave(Target target, std::optional<std::pair<u32, u32>> ways = std::nullopt,
               u32 taken = 0) {
        if (ways) {
            e_.alu(false, Alu::cmp, x64::r12, static_cast<s32>(ways->first));
            const Label second = e_.jump(Cond::not_equal);
            counted_ += taken;
            leave(Target::fixed(ways->first));
            counted_ -= taken;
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

    void interpreted(const Item& item, u32 address, u32 left, Target running_pc,
                     bool in_delay_slot = false, const void* thunk = nullptr) {
        store_pc(running_pc);
        e_.mov(true, x64::rdi, x64::rbp);
        e_.mov(true, x64::rsi, x64::rbx);
        e_.mov64(x64::rdx, u64{item.in.raw} | (u64{static_cast<u16>(item.op)} << 32));
        e_.mov32(x64::rcx, address);
        unreported(x64::r8);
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
        case EeOp::Mult:
        case EeOp::Multu:
        case EeOp::Mult1:
        case EeOp::Multu1: {
            multiplier_timing(in, slow);
            const u32 lane = item.op == EeOp::Mult1 || item.op == EeOp::Multu1 ? 1 : 0;
            const bool is_signed = item.op == EeOp::Mult || item.op == EeOp::Mult1;
            load32(x64::rax, in.rs());
            load32(x64::rcx, in.rt());
            if (is_signed) {
                e_.movsxd(x64::rax, x64::rax);
                e_.movsxd(x64::rcx, x64::rcx);
            }
            // Either way the whole product is in the low 64 bits; HI and LO take its halves,
            // sign-extended, and rd LO's, as store_ee_product() does.
            e_.imul(true, x64::rax, x64::rcx);
            e_.mov(true, x64::rcx, x64::rax);
            e_.shift(true, Shift::shr, x64::rcx, 32);
            e_.movsxd(x64::rcx, x64::rcx);
            e_.store64(hi_offset(lane), x64::rcx);
            e_.movsxd(x64::rax, x64::rax);
            e_.store64(lo_offset(lane), x64::rax);
            if (in.rd() != 0) {
                store64(in.rd());
            }
            break;
        }
        case EeOp::Mfhi:
        case EeOp::Mflo:
            multiplier_timing(in, slow);
            if (in.rd() != 0) {
                e_.load64(x64::rax, item.op == EeOp::Mfhi ? hi_offset(0) : lo_offset(0));
                store64(in.rd());
            }
            break;
        case EeOp::Mthi:
        case EeOp::Mtlo:
            multiplier_timing(in, slow);
            load64(x64::rax, in.rs());
            e_.store64(item.op == EeOp::Mthi ? hi_offset(0) : lo_offset(0), x64::rax);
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

    // What the interpreter's wait_for_multiplier() does, for an instruction that waits for
    // nothing: it goes to `slow`, for the interpreter to wait, if HI and LO or its multiplier
    // pipe aren't ready by now, which is when the interpreter would see it, the cycles so far
    // and those the block hasn't reported. Uses RCX and RDX.
    void multiplier_timing(EeInstruction in, std::vector<Label>& slow) {
        const ee_timing::Decoded d = ee_timing::decode(in.raw);
        unreported(x64::rdx); // In 32 bits, as R14 carries cycles across links
        e_.load32(x64::rcx, stall_offset);
        e_.alu(true, Alu::add, x64::rdx, x64::rcx);
        e_.load64(x64::rcx, cycles_offset);
        e_.alu(true, Alu::add, x64::rdx, x64::rcx);
        if (std::ranges::find(d.sources, ee_timing::hilo_register) != d.sources.end()) {
            e_.load64(x64::rcx, hilo_ready_offset);
            e_.alu(true, Alu::cmp, x64::rcx, x64::rdx);
            slow.push_back(e_.jump(Cond::above));
        }
        if (d.multiplier != 0) {
            e_.load64(x64::rcx, multiplier_free_offset(d.multiplier - 1u));
            e_.alu(true, Alu::cmp, x64::rcx, x64::rdx);
            slow.push_back(e_.jump(Cond::above));
            e_.mov(true, x64::rcx, x64::rdx);
            e_.alu(true, Alu::add, x64::rcx, static_cast<s32>(ee_timing::multiplier_busy));
            e_.store64(multiplier_free_offset(d.multiplier - 1u), x64::rcx);
        }
        const u32 hilo_after = d.hilo_latency != 0 ? d.hilo_latency
                               : d.destination == ee_timing::hilo_register ? d.latency
                                                                           : 0;
        if (hilo_after != 0) {
            e_.alu(true, Alu::add, x64::rdx, static_cast<s32>(hilo_after));
            e_.store64(hilo_ready_offset, x64::rdx);
        }
    }

    void branch(const Item& item, const Item& delay, u32 address, u32 through_slot) {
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

        // BEQ with a register against itself, and BGEZ on R0, are always taken: they're how B and
        // BAL are written. They go as jumps do, and pay as jumps do for being taken.
        const bool always = ((item.op == EeOp::Beq || item.op == EeOp::Beql) && in.rs() == in.rt()) ||
                            ((item.op == EeOp::Bgez || item.op == EeOp::Bgezl ||
                              item.op == EeOp::Bgezal || item.op == EeOp::Bgezall) &&
                             in.rs() == 0);
        if (always) {
            taken.reset();
            likely = false;
        }

        // A conditional branch picks its next PC now, since the delay slot may change what it
        // tested. Moves and stores leave the flags alone.
        std::optional<std::pair<u32, u32>> ways;
        if (taken && !likely) {
            ways = std::pair{relative_target, link_value};
            e_.mov32(x64::r12, link_value);
            e_.mov32(x64::r13, relative_target);
            e_.cmov(false, *taken, x64::r12, x64::r13);
            target = Target::in_r12();
        }
        if (link_31) {
            e_.store64(gpr_offset(31), static_cast<s32>(link_value));
        }

        std::optional<Label> not_taken;
        const u32 counted_at_branch = counted_;
        if (likely) {
            not_taken = e_.jump(inverse(*taken));
        }

        // The delay slot.
        counted_ = through_slot;
        if (delay.kind == Kind::Native) {
            native(delay.op, delay.in);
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
        if (ways && ways->first == ways->second) {
            // A branch to the word after its slot goes on there either way, so whether it was
            // taken can't be told from where it goes; it's charged as not taken.
            leave(Target::fixed(ways->first));
        } else if (ways) {
            leave(target, ways, costs_->taken);
        } else {
            counted_ += costs_->taken;
            leave(target);
        }

        if (not_taken) {
            // A likely branch that isn't taken skips its delay slot.
            e_.bind(*not_taken);
            counted_ = counted_at_branch + costs_->skipped;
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
    u32 counted_ = 0; // Cycles so far in the block, by its costs
    const Costs* costs_ = nullptr;
    std::size_t linked_entry_ = 0;
    std::vector<Label> stops_;
};

// The front end of the JIT's IR (docs/jit-ir.md): a block's instructions as IR, doing just what
// BlockCompiler's code does, so that a back end for any host can compile them.
class IrBuilder {
public:
    using Item = BlockCompiler::Item;
    using Costs = BlockCompiler::Costs;

    IrBuilder(VectorUnits* vector_units, std::deque<VuFields>& macro_fields)
        : vector_units_{vector_units}, macro_fields_{macro_fields} {}

    ir::Block build(u32 start, std::span<const Item> items, const Costs& costs) {
        costs_ = &costs;
        const auto count = static_cast<u32>(items.size());
        for (u32 i = 0; i < count; ++i) {
            const Item& item = items[i];
            const u32 address = start + i * 4;
            counted_ = costs.through[i];
            const u32 left = costs.most() - counted_;
            const Pc after = Pc::fixed(address + 4);
            switch (item.kind) {
            case Kind::Native: native(item.op, item.in); break;
            case Kind::Memory: memory(item, address, left, after); break;
            case Kind::Checked: checked(item, address, left, after); break;
            case Kind::Macro: macro(item, address, left, after); break;
            case Kind::Fpu: fpu(item, address, left, after); break;
            case Kind::Interpreted:
            case Kind::Last: interpret(item, address, left, after); break;
            case Kind::Branch:
                branch(item, items[i + 1], address, costs.through[i + 1]);
                return std::move(block_);
            }
            if (item.kind == Kind::Last) {
                add({.op = ir::Op::Stop});
                return std::move(block_);
            }
        }
        add({.op = ir::Op::Exit, .imm = start + count * 4});
        return std::move(block_);
    }

private:
    // The PC an instruction runs with: a fixed address, or the branch target in a value.
    struct Pc {
        u32 address = 0;
        ir::Value value = ir::none;
        static Pc fixed(u32 address) { return {address, ir::none}; }
        static Pc in(ir::Value value) { return {0, value}; }
    };

    ir::Value add(ir::Operation operation) {
        operation.counted = counted_;
        return block_.add(std::move(operation));
    }
    ir::Value constant(u64 value) { return add({.op = ir::Op::Const, .imm = value}); }
    ir::Value load(s32 offset, u8 size, bool sign = false) {
        return add(
            {.op = ir::Op::Load, .size = size, .sign = sign, .imm = static_cast<u64>(offset)});
    }
    void store(s32 offset, ir::Value value, u8 size = 8) {
        add({.op = ir::Op::Store, .size = size, .a = value, .imm = static_cast<u64>(offset)});
    }
    ir::Value binary(ir::Op op, ir::Value a, ir::Value b) {
        return add({.op = op, .a = a, .b = b});
    }
    ir::Value unary(ir::Op op, ir::Value a) { return add({.op = op, .a = a}); }
    ir::Value gpr64(u32 reg) { return reg == 0 ? constant(0) : load(gpr_offset(reg), 8); }
    ir::Value gpr32(u32 reg) { return reg == 0 ? constant(0) : load(gpr_offset(reg), 4); }
    void set_gpr(u32 reg, ir::Value value) { store(gpr_offset(reg), value); }
    static u64 extended(s32 value) { return static_cast<u64>(static_cast<s64>(value)); }

    // The interpreter's call: the instruction, its address, the cycles unreported, and those the
    // block has left, with the delay-slot flag.
    std::vector<ir::Arg> call_args(const Item& item, u32 address, u32 left, bool in_delay_slot) {
        using ArgKind = ir::Arg::Kind;
        return {{ArgKind::jit, 0},
                {ArgKind::state, 0},
                {ArgKind::constant, u64{item.in.raw} | (u64{static_cast<u16>(item.op)} << 32)},
                {ArgKind::constant, address},
                {ArgKind::unreported, 0},
                {ArgKind::constant, left | (in_delay_slot ? delay_flag : 0)}};
    }
    void interpret(const Item& item, u32 address, u32 left, Pc pc, bool in_delay_slot = false,
                   const void* thunk = nullptr) {
        add({.op = ir::Op::Interpret,
             .a = pc.value,
             .imm = pc.address,
             .call = thunk != nullptr ? thunk : reinterpret_cast<const void*>(&call_interpreter),
             .call_args = call_args(item, address, left, in_delay_slot)});
    }
    void begin(const Item& item, u32 address, u32 left, Pc pc, bool in_delay_slot,
               const void* thunk = nullptr) {
        add({.op = ir::Op::Begin,
             .a = pc.value,
             .imm = pc.address,
             .call = thunk != nullptr ? thunk : reinterpret_cast<const void*>(&call_interpreter),
             .call_args = call_args(item, address, left, in_delay_slot)});
    }
    void guard(ir::Value condition) { add({.op = ir::Op::Guard, .a = condition}); }
    void end() { add({.op = ir::Op::End}); }
    // To the fallback unless Status has `bit`.
    void require(u32 bit) {
        guard(binary(ir::Op::Eq, binary(ir::Op::And, load(status_offset, 4), constant(bit)),
                     constant(0)));
    }

    void memory(const Item& item, u32 address, u32 left, Pc pc, bool in_delay_slot = false) {
        const EeInstruction in = item.in;
        const u32 rs = in.rs();
        const u32 rt = in.rt();
        enum class Holder { gpr, fpr, vf };
        struct Access {
            bool store;
            u8 size;
            bool sign = false;
            Holder holder = Holder::gpr;
            u32 usable = 0;
        };
        Access access{};
        switch (item.op) {
        case EeOp::Lb: access = {false, 1, true}; break;
        case EeOp::Lbu: access = {false, 1}; break;
        case EeOp::Lh: access = {false, 2, true}; break;
        case EeOp::Lhu: access = {false, 2}; break;
        case EeOp::Lw: access = {false, 4, true}; break;
        case EeOp::Lwu: access = {false, 4}; break;
        case EeOp::Ld: access = {false, 8}; break;
        case EeOp::Lq: access = {false, 16}; break;
        case EeOp::Sb: access = {true, 1}; break;
        case EeOp::Sh: access = {true, 2}; break;
        case EeOp::Sw: access = {true, 4}; break;
        case EeOp::Sd: access = {true, 8}; break;
        case EeOp::Sq: access = {true, 16}; break;
        case EeOp::Lwc1: access = {false, 4, false, Holder::fpr, cop0::status_cu1}; break;
        case EeOp::Swc1: access = {true, 4, false, Holder::fpr, cop0::status_cu1}; break;
        case EeOp::Lqc2: access = {false, 16, false, Holder::vf, cop0::status_cu2}; break;
        default: access = {true, 16, false, Holder::vf, cop0::status_cu2}; break; // SQC2
        }
        if ((!access.store && rt == 0 && access.holder != Holder::fpr) ||
            (access.holder == Holder::vf && vector_units_ == nullptr)) {
            interpret(item, address, left, pc, in_delay_slot);
            return;
        }

        begin(item, address, left, pc, in_delay_slot, reinterpret_cast<const void*>(&call_memory));
        if (access.usable != 0) {
            require(access.usable);
        }
        // The guest register's host address, for a quadword.
        const auto held = [&] {
            return access.holder == Holder::vf
                       ? constant(
                             reinterpret_cast<u64>(vector_units_->vu0().registers().vf[rt].data()))
                       : add({.op = ir::Op::StateAddr, .imm = static_cast<u64>(gpr_offset(rt))});
        };
        ir::Value at = binary(ir::Op::Add32, gpr32(rs), constant(extended(in.signed_immediate())));
        if (access.size == 16) {
            at = binary(ir::Op::And, at, constant(0xFFFFFFF0)); // LQ and SQ ignore the low bits
        }
        const ir::Value host =
            add({.op = ir::Op::HostAddr, .size = access.size, .sign = access.store, .a = at});
        if (access.size == 16) {
            if (access.store) {
                add({.op = ir::Op::Copy16, .a = held(), .b = host});
            } else {
                add({.op = ir::Op::Copy16, .a = host, .b = held()});
            }
        } else if (access.store) {
            const ir::Value value =
                access.holder == Holder::fpr ? load(fpr_offset(rt), 4) : load(gpr_offset(rt), 8);
            add({.op = ir::Op::StoreHost, .size = access.size, .a = host, .b = value});
        } else {
            const ir::Value value =
                add({.op = ir::Op::LoadHost, .size = access.size, .sign = access.sign, .a = host});
            if (access.holder == Holder::fpr) {
                store(fpr_offset(rt), value, 4);
            } else {
                set_gpr(rt, value);
            }
        }
        end();
    }

    void macro(const Item& item, u32 address, u32 left, Pc pc, bool in_delay_slot = false) {
        const auto thunk = reinterpret_cast<const void*>(&call_macro);
        const VuUpperOp op = VectorUnits::decode_macro_arithmetic(item.in.raw);
        if (op.run == nullptr || vector_units_ == nullptr) {
            interpret(item, address, left, pc, in_delay_slot, thunk);
            return;
        }
        const VuFields& fields = macro_fields_.emplace_back(op.fields);
        using ArgKind = ir::Arg::Kind;
        begin(item, address, left, pc, in_delay_slot, thunk);
        require(cop0::status_cu2);
        // While VU0 runs a microprogram, the instruction waits for it, as the interpreter does.
        guard(add({.op = ir::Op::Call,
                   .call = reinterpret_cast<const void*>(&vu0_running),
                   .call_args = {{ArgKind::constant, reinterpret_cast<u64>(vector_units_)}}}));
        add({.op = ir::Op::Call,
             .size = 0,
             .call = reinterpret_cast<const void*>(op.run),
             .call_args = {{ArgKind::constant, reinterpret_cast<u64>(&vector_units_->vu0())},
                           {ArgKind::constant, reinterpret_cast<u64>(&fields)}}});
        end();
    }

    void fpu(const Item& item, u32 address, u32 left, Pc pc, bool in_delay_slot = false) {
        using ArgKind = ir::Arg::Kind;
        begin(item, address, left, pc, in_delay_slot);
        require(cop0::status_cu1);
        add({.op = ir::Op::Call,
             .size = 0,
             .call = reinterpret_cast<const void*>(ee_fpu_function(item.op)),
             .call_args = {{ArgKind::state, 0}, {ArgKind::constant, item.in.raw}}});
        end();
    }

    // What wait_for_multiplier() does, for an instruction that waits for nothing: to the
    // fallback if HI and LO or its pipe aren't ready by now.
    void multiplier_timing(EeInstruction in) {
        const ee_timing::Decoded d = ee_timing::decode(in.raw);
        const ir::Value now =
            binary(ir::Op::Add,
                   binary(ir::Op::Add, add({.op = ir::Op::Unreported}), load(stall_offset, 4)),
                   load(cycles_offset, 8));
        if (std::ranges::find(d.sources, ee_timing::hilo_register) != d.sources.end()) {
            guard(binary(ir::Op::Gtu, load(hilo_ready_offset, 8), now));
        }
        if (d.multiplier != 0) {
            const s32 pipe = multiplier_free_offset(d.multiplier - 1u);
            guard(binary(ir::Op::Gtu, load(pipe, 8), now));
            store(pipe, binary(ir::Op::Add, now, constant(ee_timing::multiplier_busy)));
        }
        const u32 hilo_after = d.hilo_latency != 0                         ? d.hilo_latency
                               : d.destination == ee_timing::hilo_register ? d.latency
                                                                           : 0;
        if (hilo_after != 0) {
            store(hilo_ready_offset, binary(ir::Op::Add, now, constant(hilo_after)));
        }
    }

    void checked(const Item& item, u32 address, u32 left, Pc pc, bool in_delay_slot = false) {
        const EeInstruction in = item.in;
        begin(item, address, left, pc, in_delay_slot);
        switch (item.op) {
        case EeOp::Addi: {
            const ir::Value a = gpr32(in.rs());
            const ir::Value b = constant(extended(in.signed_immediate()));
            const ir::Value sum = binary(ir::Op::Add32, a, b);
            guard(binary(ir::Op::Overflow32, a, b));
            if (in.rt() != 0) {
                set_gpr(in.rt(), sum);
            }
            break;
        }
        case EeOp::Mtc1:
            require(cop0::status_cu1);
            store(fpr_offset(in.rd()), gpr32(in.rt()), 4);
            break;
        case EeOp::Mult:
        case EeOp::Multu:
        case EeOp::Mult1:
        case EeOp::Multu1: {
            multiplier_timing(in);
            const u32 lane = item.op == EeOp::Mult1 || item.op == EeOp::Multu1 ? 1 : 0;
            const bool is_signed = item.op == EeOp::Mult || item.op == EeOp::Mult1;
            const ir::Op extend = is_signed ? ir::Op::Sext32 : ir::Op::Zext32;
            const ir::Value product =
                binary(ir::Op::Mul, unary(extend, gpr32(in.rs())), unary(extend, gpr32(in.rt())));
            store(hi_offset(lane),
                  unary(ir::Op::Sext32, binary(ir::Op::Shr, product, constant(32))));
            const ir::Value low = unary(ir::Op::Sext32, product);
            store(lo_offset(lane), low);
            if (in.rd() != 0) {
                set_gpr(in.rd(), low);
            }
            break;
        }
        case EeOp::Mfhi:
        case EeOp::Mflo:
            multiplier_timing(in);
            if (in.rd() != 0) {
                set_gpr(in.rd(), load(item.op == EeOp::Mfhi ? hi_offset(0) : lo_offset(0), 8));
            }
            break;
        case EeOp::Mthi:
        case EeOp::Mtlo:
            multiplier_timing(in);
            store(item.op == EeOp::Mthi ? hi_offset(0) : lo_offset(0), gpr64(in.rs()));
            break;
        default: // MFC1
            require(cop0::status_cu1);
            if (in.rt() != 0) {
                set_gpr(in.rt(), unary(ir::Op::Sext32, load(fpr_offset(in.rd()), 4)));
            }
            break;
        }
        end();
    }

    void branch(const Item& item, const Item& delay, u32 address, u32 through_slot) {
        const EeInstruction in = item.in;
        const u32 link_value = address + 8;
        const u32 relative_target = address + 4 + (static_cast<u32>(in.signed_immediate()) << 2);
        const auto link = [&](u32 reg) {
            set_gpr(reg, constant(extended(static_cast<s32>(link_value))));
        };

        ir::Value taken = ir::none; // 1 if a conditional branch is taken
        bool likely = false;
        bool link_31 = false;
        Pc target = Pc::fixed(relative_target);

        switch (item.op) {
        case EeOp::J:
        case EeOp::Jal:
            target = Pc::fixed(((address + 4) & 0xF0000000) | (in.target() << 2));
            link_31 = item.op == EeOp::Jal;
            break;
        case EeOp::Jr:
        case EeOp::Jalr:
            target = Pc::in(gpr32(in.rs()));
            if (item.op == EeOp::Jalr && in.rd() != 0) {
                link(in.rd());
            }
            break;
        case EeOp::Beq:
        case EeOp::Beql:
        case EeOp::Bne:
        case EeOp::Bnel: {
            const ir::Value equal = binary(ir::Op::Eq, gpr64(in.rs()), gpr64(in.rt()));
            taken = item.op == EeOp::Beq || item.op == EeOp::Beql
                        ? equal
                        : binary(ir::Op::Xor, equal, constant(1));
            likely = item.op == EeOp::Beql || item.op == EeOp::Bnel;
            break;
        }
        default: {
            const ir::Value value = gpr64(in.rs());
            switch (item.op) {
            case EeOp::Blez:
            case EeOp::Blezl: taken = binary(ir::Op::Lt, value, constant(1)); break;
            case EeOp::Bgtz:
            case EeOp::Bgtzl: taken = binary(ir::Op::Lt, constant(0), value); break;
            case EeOp::Bltz:
            case EeOp::Bltzl:
            case EeOp::Bltzal:
            case EeOp::Bltzall: taken = binary(ir::Op::Lt, value, constant(0)); break;
            default:
                taken = binary(ir::Op::Xor, binary(ir::Op::Lt, value, constant(0)), constant(1));
                break;
            }
            likely = item.op == EeOp::Blezl || item.op == EeOp::Bgtzl || item.op == EeOp::Bltzl ||
                     item.op == EeOp::Bgezl || item.op == EeOp::Bltzall || item.op == EeOp::Bgezall;
            link_31 = item.op == EeOp::Bltzal || item.op == EeOp::Bgezal ||
                      item.op == EeOp::Bltzall || item.op == EeOp::Bgezall;
            break;
        }
        }

        // B and BAL, written as BEQ of a register with itself and BGEZ of R0, go as jumps do.
        const bool always =
            ((item.op == EeOp::Beq || item.op == EeOp::Beql) && in.rs() == in.rt()) ||
            ((item.op == EeOp::Bgez || item.op == EeOp::Bgezl || item.op == EeOp::Bgezal ||
              item.op == EeOp::Bgezall) &&
             in.rs() == 0);
        if (always) {
            taken = ir::none;
            likely = false;
        }

        // A conditional branch picks its next PC before the delay slot, which may change what
        // it tested.
        std::optional<std::pair<u32, u32>> ways;
        if (taken != ir::none && !likely) {
            ways = std::pair{relative_target, link_value};
            target = Pc::in(add({.op = ir::Op::Select,
                                 .a = taken,
                                 .b = constant(relative_target),
                                 .c = constant(link_value)}));
        }
        if (link_31) {
            link(31);
        }
        if (likely) {
            // A likely branch that isn't taken skips its delay slot.
            const ir::Value not_taken = binary(ir::Op::Xor, taken, constant(1));
            add({.op = ir::Op::ExitIf, .b = not_taken, .imm = link_value});
            block_.operations.back().counted = counted_ + costs_->skipped;
        }

        counted_ = through_slot;
        switch (delay.kind) {
        case Kind::Native: native(delay.op, delay.in); break;
        case Kind::Memory: memory(delay, address + 4, 0, target, true); break;
        case Kind::Checked: checked(delay, address + 4, 0, target, true); break;
        case Kind::Macro: macro(delay, address + 4, 0, target, true); break;
        case Kind::Fpu: fpu(delay, address + 4, 0, target, true); break;
        default: interpret(delay, address + 4, 0, target, true); break;
        }

        if (ways && ways->first == ways->second) {
            // A branch to the word after its slot goes on there either way; it's charged as not
            // taken.
            add({.op = ir::Op::Exit, .imm = ways->first});
        } else if (ways) {
            const ir::Value first = binary(ir::Op::Eq, target.value, constant(ways->first));
            add({.op = ir::Op::ExitIf, .b = first, .imm = ways->first});
            block_.operations.back().counted = counted_ + costs_->taken;
            add({.op = ir::Op::Exit, .imm = ways->second});
        } else if (target.value != ir::none) {
            add({.op = ir::Op::Exit, .a = target.value});
            block_.operations.back().counted = counted_ + costs_->taken;
        } else {
            add({.op = ir::Op::Exit, .imm = target.address});
            block_.operations.back().counted = counted_ + costs_->taken;
        }
    }

    void native(EeOp op, EeInstruction in) {
        const u32 rs = in.rs();
        const u32 rt = in.rt();
        const u32 rd = in.rd();
        const u64 sa = in.sa();
        const u64 immediate = extended(static_cast<s32>(in.signed_immediate()));
        const u64 zero_extended = in.immediate();
        if (BlockCompiler::destination(op, in) == 0u) {
            return;
        }
        const auto shift = [&](ir::Op kind, u32 to, ir::Value value, ir::Value amount) {
            set_gpr(to, binary(kind, value, amount));
        };
        switch (op) {
        case EeOp::Sll: shift(ir::Op::Shl32, rd, gpr32(rt), constant(sa)); break;
        case EeOp::Srl: shift(ir::Op::Shr32, rd, gpr32(rt), constant(sa)); break;
        case EeOp::Sra: shift(ir::Op::Sar32, rd, gpr32(rt), constant(sa)); break;
        case EeOp::Sllv: shift(ir::Op::Shl32, rd, gpr32(rt), gpr32(rs)); break;
        case EeOp::Srlv: shift(ir::Op::Shr32, rd, gpr32(rt), gpr32(rs)); break;
        case EeOp::Srav: shift(ir::Op::Sar32, rd, gpr32(rt), gpr32(rs)); break;
        case EeOp::Dsll: shift(ir::Op::Shl, rd, gpr64(rt), constant(sa)); break;
        case EeOp::Dsrl: shift(ir::Op::Shr, rd, gpr64(rt), constant(sa)); break;
        case EeOp::Dsra: shift(ir::Op::Sar, rd, gpr64(rt), constant(sa)); break;
        case EeOp::Dsll32: shift(ir::Op::Shl, rd, gpr64(rt), constant(sa + 32)); break;
        case EeOp::Dsrl32: shift(ir::Op::Shr, rd, gpr64(rt), constant(sa + 32)); break;
        case EeOp::Dsra32: shift(ir::Op::Sar, rd, gpr64(rt), constant(sa + 32)); break;
        case EeOp::Dsllv: shift(ir::Op::Shl, rd, gpr64(rt), gpr32(rs)); break;
        case EeOp::Dsrlv: shift(ir::Op::Shr, rd, gpr64(rt), gpr32(rs)); break;
        case EeOp::Dsrav: shift(ir::Op::Sar, rd, gpr64(rt), gpr32(rs)); break;
        case EeOp::Movz:
        case EeOp::Movn: {
            // RS goes to RD if RT is zero (MOVZ) or isn't (MOVN); otherwise RD keeps its value.
            const ir::Value test = gpr64(rt);
            const ir::Value moved = gpr64(rs);
            const ir::Value kept = gpr64(rd);
            set_gpr(rd, op == EeOp::Movn
                            ? add({.op = ir::Op::Select, .a = test, .b = moved, .c = kept})
                            : add({.op = ir::Op::Select, .a = test, .b = kept, .c = moved}));
            break;
        }
        case EeOp::Addu: set_gpr(rd, binary(ir::Op::Add32, gpr32(rs), gpr32(rt))); break;
        case EeOp::Subu: set_gpr(rd, binary(ir::Op::Sub32, gpr32(rs), gpr32(rt))); break;
        case EeOp::Daddu: set_gpr(rd, binary(ir::Op::Add, gpr64(rs), gpr64(rt))); break;
        case EeOp::Dsubu: set_gpr(rd, binary(ir::Op::Sub, gpr64(rs), gpr64(rt))); break;
        case EeOp::And: set_gpr(rd, binary(ir::Op::And, gpr64(rs), gpr64(rt))); break;
        case EeOp::Or: set_gpr(rd, binary(ir::Op::Or, gpr64(rs), gpr64(rt))); break;
        case EeOp::Xor: set_gpr(rd, binary(ir::Op::Xor, gpr64(rs), gpr64(rt))); break;
        case EeOp::Nor:
            set_gpr(rd, unary(ir::Op::Not, binary(ir::Op::Or, gpr64(rs), gpr64(rt))));
            break;
        case EeOp::Slt: set_gpr(rd, binary(ir::Op::Lt, gpr64(rs), gpr64(rt))); break;
        case EeOp::Sltu: set_gpr(rd, binary(ir::Op::Ltu, gpr64(rs), gpr64(rt))); break;
        case EeOp::Addiu: set_gpr(rt, binary(ir::Op::Add32, gpr32(rs), constant(immediate))); break;
        case EeOp::Daddiu: set_gpr(rt, binary(ir::Op::Add, gpr64(rs), constant(immediate))); break;
        case EeOp::Slti: set_gpr(rt, binary(ir::Op::Lt, gpr64(rs), constant(immediate))); break;
        case EeOp::Sltiu: set_gpr(rt, binary(ir::Op::Ltu, gpr64(rs), constant(immediate))); break;
        case EeOp::Andi:
            set_gpr(rt, binary(ir::Op::And, gpr64(rs), constant(zero_extended)));
            break;
        case EeOp::Ori: set_gpr(rt, binary(ir::Op::Or, gpr64(rs), constant(zero_extended))); break;
        case EeOp::Xori:
            set_gpr(rt, binary(ir::Op::Xor, gpr64(rs), constant(zero_extended)));
            break;
        case EeOp::Lui:
            set_gpr(rt,
                    constant(extended(static_cast<s32>(static_cast<u32>(zero_extended) << 16))));
            break;
        default: break;
        }
    }

    VectorUnits* vector_units_;
    std::deque<VuFields>& macro_fields_;
    const Costs* costs_ = nullptr;
    u32 counted_ = 0;
    ir::Block block_;
};

// What a block costs, by ee_timing.h's rules applied once, as it's compiled: pairing, fetch by
// doublewords and the latencies between its own instructions, with every register ready as it
// starts and every access hitting the caches. What the running block waits for memory, devices
// and HI and LO, the interpreter's path charges as it goes. So it's an estimate, as the playable
// emulator's timing may be (docs/layers.md). With `unit`, each instruction costs one cycle, as
// the interpreter charges without timing, so that the two can be held to the same results.
BlockCompiler::Costs block_costs(u32 start, std::span<const BlockCompiler::Item> items,
                                 bool unit) {
    BlockCompiler::Costs costs;
    const auto count = static_cast<u32>(items.size());
    if (unit) {
        for (u32 i = 0; i < count; ++i) {
            costs.through.push_back(i + 1);
        }
        return costs;
    }

    ee_timing::State timing;
    constexpr u64 begin = 1000; // After every register is ready
    u64 now = begin;
    // Fetch runs ahead of issue in running code, so the block's first doubleword is taken to be
    // in already, and each after it a cycle later.
    timing.fetched = (start >> 3) - 1;
    timing.fetched_at = begin - 2;
    for (u32 i = 0; i < count; ++i) {
        const u32 address = start + i * 4;
        ee_timing::Decoded decoded = ee_timing::decode(items[i].in.raw);
        decoded.hilo_latency = 0;
        for (u8& source : decoded.sources) {
            source = source == 65 ? 0 : source; // HI and LO
        }
        const ee_timing::Issue issue = timing.issue(decoded, address, now, 0, false);
        now += issue.spent;
        u32 stall = issue.wait;
        timing.stall_at_issue = stall;
        const bool branch = items[i].kind == Kind::Branch;
        const bool slot = i > 0 && items[i - 1].kind == Kind::Branch;
        timing.retire(decoded, address, stall,
                      branch ? ee_timing::Flow::Branch
                             : slot ? ee_timing::Flow::Slot : ee_timing::Flow::Sequential);
        now += stall;
        costs.through.push_back(static_cast<u32>(now - begin));
    }

    if (count >= 2 && items[count - 2].kind == Kind::Branch) {
        // A taken branch loses a fetch cycle when its slot is in the next doubleword, and JR and
        // JALR one more; a branch-likely that skips its slot waits.
        const u32 branch = start + (count - 2) * 4;
        const EeOp op = items[count - 2].op;
        costs.taken = ((branch + 4) >> 3 != branch >> 3 ? 1 : 0) +
                      (op == EeOp::Jr || op == EeOp::Jalr ? ee_timing::register_jump : 0);
        costs.skipped = ee_timing::likely_skipped;
    }
    return costs;
}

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
    if (const char* ir = std::getenv("PS2EMU_JIT_IR"); ir != nullptr && ir[0] == '1') {
        use_ir_ = true;
    }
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
    // Keeps calls from blocks 16-byte aligned, below the spill slots.
    e.alu(true, Alu::sub, x64::rsp, 8 + ir::spill_slots * 8);
    e.mov(true, x64::rbx, x64::rdi);
    e.mov(true, x64::rbp, x64::rsi);
    e.mov(true, x64::r15, x64::rcx);
    e.jump_to(x64::rdx);

    const std::size_t exit = e.size();
    e.alu(true, Alu::add, x64::rsp, 8 + ir::spill_slots * 8);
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
        static_cast<s32>(offsetof(ChainLink, cycles)),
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

bool EeJit::compare_due(const EeState& state, u32 cycles) const {
    // Count reaching Compare on any of the block's instructions, the last included, would
    // interrupt it before that instruction runs, as the interpreter takes it.
    const u32 ahead = state.cop0[cop0::compare] - state.cop0[cop0::count];
    return ahead - 1 < cycles;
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

    const Block* block = nullptr;
    if (const auto found = blocks_.find(pc);
        found != blocks_.end() && found->second->physical_start == translation->address) {
        block = found->second.get();
    } else if (!may_compile) {
        return nullptr;
    } else {
        block = compile(pc, translation->address);
        if (block == nullptr) {
            return nullptr;
        }
    }

    recent = {pc, block, context, state.tlb_generation};
    return block->code != nullptr ? block : nullptr;
}

const EeJit::Block* EeJit::compile(u32 virtual_start, u32 physical_start) {
    if (bus_.host(physical_start) == nullptr) {
        return nullptr; // Code in a device, which runs in the interpreter.
    }
    if (code_.size() - code_used_ < largest_block_code) {
        forget_code();
    }
    std::unique_ptr<Block> block = build(virtual_start, physical_start, longest_block);
    const Block* result = block.get();
    blocks_[virtual_start] = std::move(block);
    return result;
}

// A block from the same start that fits in `cycles`, or nothing if none can be made now.
// Running the slice's last few instructions as a short block, rather than one at a time in the
// interpreter, matters in one domain, where slices are short.
const EeJit::Block* EeJit::shorter_block(const Block& block, u64 cycles) {
    // Instructions can cost more or less than a cycle each, so the longest that fits is found
    // by trying.
    for (u32 most = std::bit_floor(static_cast<u32>(std::min<u64>(cycles, longest_block / 2)));
         most != 0; most /= 2) {
        std::unique_ptr<Block>& shorter = block.shorter[std::countr_zero(most)];
        if (!shorter) {
            // Making room would forget `block` itself, so the interpreter runs this one instead.
            if (code_.size() - code_used_ < largest_block_code) {
                return nullptr;
            }
            shorter = build(block.virtual_start, block.physical_start, most);
        }
        if (shorter->code != nullptr && shorter->cycles <= cycles) {
            return shorter.get();
        }
    }
    return nullptr;
}

std::unique_ptr<EeJit::Block> EeJit::build(u32 virtual_start, u32 physical_start, u32 most) {
    ++blocks_compiled_;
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
        return BlockCompiler::Item{in, op, classify(op, in, virtual_start + index * 4)};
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
    // A call out is told the cycles the block has left in eight bits, so a block that would
    // cost more stops sooner, never between a branch and its slot.
    BlockCompiler::Costs costs = block_costs(virtual_start, items, unit_costs_);
    while (!items.empty() && costs.most() > 0xFF) {
        items.pop_back();
        while (!items.empty() && items.back().kind == Kind::Branch) {
            items.pop_back();
        }
        end = End::Longest;
        costs = block_costs(virtual_start, items, unit_costs_);
    }
    if (items.empty()) {
        end = End::Empty;
    }

    auto block = std::make_unique<Block>(
        Block{virtual_start, physical_start, static_cast<u32>(items.size()), nullptr});
    block->cycles = items.empty() ? 0 : costs.most();
    block->end = static_cast<u8>(end);
    block->end_op = end_op;

    if (!items.empty() && use_ir_) {
        const ir::Block block_ir =
            IrBuilder{vector_units_, macro_fields_}.build(virtual_start, items, costs);
        const ir::X64Runtime runtime{
            pc_offset,
            next_pc_offset,
            load_table_offset,
            store_table_offset,
            page_bits,
            static_cast<u32>(fast_page_entries),
            exit_,
            link_checks_,
            reinterpret_cast<const void*>(&call_chain),
            [this] { return reinterpret_cast<u64>(&chain_links_.emplace_back()); }};
        const auto compiled = ir::compile_x64(block_ir, runtime, code_.data() + code_used_);
        if (compiled && compiled->bytes.size() <= largest_block_code) {
            std::memcpy(code_.data() + code_used_, compiled->bytes.data(), compiled->bytes.size());
            block->code = code_.data() + code_used_;
            block->linked = block->code + compiled->linked_entry;
            note_compiled_code(block->code, compiled->bytes.size(), "ee", virtual_start);
            code_used_ = (code_used_ + compiled->bytes.size() + 15) & ~std::size_t{15};
        }
    } else if (!items.empty()) {
        Emitter emitter{code_.subspan(code_used_, largest_block_code)};
        BlockCompiler compiler{emitter,       exit_,        vector_units_,
                               macro_fields_, chain_links_, link_checks_};
        compiler.compile(virtual_start, items, costs);
        if (!emitter.overflowed()) {
            block->code = code_.data() + code_used_;
            block->linked = block->code + compiler.linked_entry();
            note_compiled_code(block->code, emitter.size(), "ee", virtual_start);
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
    interpreter_.spend(state, pending);

    const u32 expected_pc = state.pc;
    const u64 forgotten = forgotten_;
    interpreter_.execute_fetched(state, static_cast<EeOp>(raw_and_op >> 32),
                                 EeInstruction{static_cast<u32>(raw_and_op)}, address,
                                 (left_and_delay & delay_flag) != 0);

    // The block carries on only if nothing changed under it, and the run has the rest of it.
    return state.pc == expected_pc && !state.in_delay_slot && forgotten == forgotten_ &&
           state.stall == 0 && has_rest(left_and_delay & 0xFF) && !ee_interrupt_pending(state) &&
           !interpreter_.poll_armed();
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
    // A load or store to uncached memory waits, which only the interpreter's path charges.
    // Stores to uncached-accelerated memory rarely wait, as its buffer gathers them, and games
    // make tens of millions a minute (Sonic's level), so they keep the fast path, uncharged.
    if (host != nullptr && (translation->scratchpad || translation->cache == EeCacheMode::Cached ||
                            (store && translation->cache != EeCacheMode::Uncached))) {
        const u32 page = address >> page_bits;
        auto& table = store ? fast_pages_->store : fast_pages_->load;
        table[page % fast_page_entries] = {page, 0, host};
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
    return has_rest(left_and_delay & 0xFF);
}

bool EeJit::has_rest(u32 left) {
    // Short only by the run's target, it may pass its budget to finish the block, as run() lets a
    // whole block; or, if something is due before then, go on to that, where any run stops.
    if (interpreter_.remaining_cycles() < left) {
        pass(left);
    }
    return interpreter_.remaining_cycles() >= left;
}

void EeJit::pass(u64 cycles) {
    if (may_pass_ == 0) {
        return;
    }
    // The run's target alone stops it short of `cycles` more, which can depend on the host, and
    // stopping there would cut a block, changing its cost. If nothing is due before the block's
    // end, it finishes the block and stops after it, where it would have got to in any run; if
    // something is, it goes on to that, where any run stops.
    const u64 over = cycles - interpreter_.remaining_cycles();
    if (over <= may_pass_) {
        interpreter_.set_remaining_cycles(cycles);
        passed_ = true;
    } else {
        interpreter_.set_remaining_cycles(interpreter_.remaining_cycles() + may_pass_);
    }
    may_pass_ = 0;
}

// The checks run() makes before entering a block, in the same order, so that a chained block
// runs exactly when run() would have run it. It never compiles: making room could reuse the
// memory the calling block is running from, so a block that isn't ready goes back to run().
EeJit::ChainTarget EeJit::chain(EeState& state, u32 unreported, ChainLink& link) {
    interpreter_.spend(state, unreported);
    if (passed_ || interpreter_.remaining_cycles() == 0 || state.in_delay_slot ||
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

    if (block->cycles > interpreter_.remaining_cycles()) {
        if (may_pass_ != 0) {
            return {nullptr, nullptr}; // run() finishes it, past the budget (see there)
        }
        block = shorter_block(*block, interpreter_.remaining_cycles());
        if (block == nullptr) {
            return {nullptr, nullptr};
        }
    }
    if (compare_due(state, block->cycles) ||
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
    if (!link_key_.unlinked && block == link.block && block->linked != nullptr) {
        link.entry = block->linked;
        link.epoch = link_epoch_;
        link.length = block->length;
        link.cycles = block->cycles;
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
    if (block->cycles > interpreter_.remaining_cycles()) {
        return Fallback::SliceEnd;
    }
    return compare_due(state, block->cycles) ? Fallback::Compare : Fallback::Other;
}

EeEngine::Counts EeJit::counts() const {
    Counts counts = {
        {"blocks compiled", blocks_compiled_},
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
    // Whether a poll loop's pass is skipped depends on the run having time for it, which mustn't
    // depend on where the host stopped the run; skipped, it spends the run, idle, either way.
    interpreter_.set_remaining_cycles(max_cycles + may_pass_);
    if (interpreter_.start_run(state)) {
        return interpreter_.take_elapsed_cycles();
    }
    interpreter_.set_remaining_cycles(max_cycles);
    passed_ = false;

    // Having passed the target to finish a block, the run stops after it.
    while (interpreter_.remaining_cycles() > 0 && !passed_) {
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

        if (block != nullptr && block->cycles > interpreter_.remaining_cycles()) {
            pass(block->cycles);
        }
        bool cut_short = false;
        if (block != nullptr && block->cycles > interpreter_.remaining_cycles()) {
            block = shorter_block(*block, interpreter_.remaining_cycles());
            cut_short = block == nullptr;
        }
        if (block == nullptr || block->cycles > interpreter_.remaining_cycles() ||
            compare_due(state, block->cycles) ||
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
