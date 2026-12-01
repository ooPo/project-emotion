#include "ee/ee_jit.h"

#include "sim/det_log.h"
#include <cstdio>

#include "common/perf_map.h"
#include "ee/ee_fpu.h"

#include "ee/ee_decoder.h"
#include "ee/ee_exceptions.h"
#include "ee/ee_link.h"
#include "ee/ee_mmi.h"
#include "jit/ir.h"
#include "jit/ir_x64.h"
#include "vu/vu_ir.h"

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

namespace {

// Room for the heaviest scenes' code, shorter copies and all. At 64 MB, Shadow of the Colossus's
// and Gran Turismo 4's filled it every few seconds, and everything was compiled again; only the
// pages written to take memory.
constexpr std::size_t code_size = 256 * 1024 * 1024;
// The most one block can take, so a block is never cut short by the buffer filling up.
constexpr std::size_t largest_block_code = 64 * 1024;

constexpr u32 page_bits = EeInterpreter::page_bits;
constexpr u32 ksu_mask = 0x18; // Status.KSU, which is 0 in the kernel's mode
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
constexpr auto fcr31_offset = static_cast<s32>(offsetof(EeState, fcr31));
constexpr s32 fpr_offset(u32 reg) {
    return static_cast<s32>(offsetof(EeState, fpr) + reg * sizeof(u32));
}
constexpr auto sa_offset = static_cast<s32>(offsetof(EeState, sa));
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

constexpr s32 load_table_offset = static_cast<s32>(offsetof(EeJit::FastPages, load));
constexpr s32 store_table_offset = static_cast<s32>(offsetof(EeJit::FastPages, store));
constexpr auto fast_page_entries = static_cast<s32>(EeJit::fast_page_entries);
static_assert(sizeof(EeJit::FastPage) == 16 && offsetof(EeJit::FastPage, host) == 8);

// How a block treats each instruction.
enum class Kind {
    Native,      // Compiled to x86-64
    Branch,      // Compiled, with its delay slot, and ends the block
    Memory,      // A load or store, compiled with the interpreter behind it
    Checked,     // Compiled, with the interpreter behind it when it overflows or can't run
    Macro,       // A COP2 macro instruction, run by the vector units without the interpreter
    Fpu,         // An FPU instruction, called directly once COP1 is known to be usable
    Mmi,         // A multimedia instruction, called directly, with HI and LO's timing checked
    Interpreted, // Handed to the interpreter
    Last,        // Handed to the interpreter, and ends the block, as it may change the flow
};

bool is_mmi(EeOp op) {
    switch (op) {
#define X(op, name) case EeOp::op:
        EE_MMI_OPS(X)
#undef X
        return true;
    default: return false;
    }
}

bool is_idle_loop_branch(EeInstruction in, u32 address) {
    const u32 target = address + 4 + (static_cast<u32>(in.signed_immediate()) << 2);
    return in.rs() == 0 && in.rt() == 0 && target <= address &&
           address - target <= longest_idle_loop;
}

bool plain_cop0_read(u32 reg) {
    return reg != cop0::random && reg != cop0::count && reg != cop0::debug && reg != cop0::perf;
}
bool plain_cop0_write(u32 reg) {
    return reg == cop0::epc || reg == cop0::error_epc;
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
    case EeOp::Mfsa:
    case EeOp::Mtsa:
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
    case EeOp::Sqc2:
    case EeOp::Lwl:
    case EeOp::Lwr:
    case EeOp::Ldl:
    case EeOp::Ldr:
    case EeOp::Swl:
    case EeOp::Swr:
    case EeOp::Sdl:
    case EeOp::Sdr: return Kind::Memory;

    case EeOp::Addi:
    case EeOp::Add:
    case EeOp::Sub:
    case EeOp::Dadd:
    case EeOp::Dsub:
    case EeOp::Qmfc2:
    case EeOp::Qmtc2:
    case EeOp::Cfc2:
    case EeOp::Ctc2:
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

    // COP0's moves of what's only held, compiled while COP0 is usable, as in the kernel, where
    // most are: the kernel's handlers read Status, Cause and EPC and write EPC back (D11,
    // granularity.md). Random and Count move with time; the debug and performance groups are
    // chosen by the instruction's low bits; a write to anything else may change the mode, the
    // timer or the translation, so it ends the block, as below.
    case EeOp::Mfc0: return plain_cop0_read(in.rd()) ? Kind::Checked : Kind::Interpreted;
    case EeOp::Mtc0: return plain_cop0_write(in.rd()) ? Kind::Checked : Kind::Last;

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
    case EeOp::Bgezall:
    // The FPU's branches test the condition its compares leave in FCR31, while COP1 is usable.
    // Only where the JIT is told to compile them (EeEngine::compile_fpu_branches()); build()
    // has them end a block otherwise.
    case EeOp::Bc1f:
    case EeOp::Bc1t:
    case EeOp::Bc1fl:
    case EeOp::Bc1tl: return Kind::Branch;

    // These can change the flow, the mode, the translation or the timer, so a block ends after
    // them and the next one starts from whatever they left.
    case EeOp::Syscall:
    case EeOp::Break:
    case EeOp::Bc0f:
    case EeOp::Bc0t:
    case EeOp::Bc0fl:
    case EeOp::Bc0tl:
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

    default:
        return ee_fpu_function(op) != nullptr ? Kind::Fpu
               : is_mmi(op)                   ? Kind::Mmi
                                              : Kind::Interpreted;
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
void call_mmi(EeState* state, u64 raw_and_op) {
    execute_ee_mmi(*state, static_cast<EeOp>(raw_and_op >> 32),
                   EeInstruction{static_cast<u32>(raw_and_op)});
}

u64 vu0_running(const VectorUnits* units) {
    return units->vu0_busy() ? 1 : 0;
}

// For each DEST, all ones in the lanes it selects, X first, which compiled moves blend with.
constexpr std::array<std::array<u32, 4>, 16> make_dest_lanes() {
    std::array<std::array<u32, 4>, 16> lanes{};
    for (u32 dest = 0; dest < 16; ++dest) {
        for (u32 lane = 0; lane < 4; ++lane) {
            lanes[dest][lane] = ((dest >> (3 - lane)) & 1) != 0 ? 0xFFFFFFFF : 0;
        }
    }
    return lanes;
}
alignas(16) constexpr std::array<std::array<u32, 4>, 16> dest_lanes = make_dest_lanes();

constexpr u32 delay_flag = 1u << 8;

// One instruction of a block, and how the block treats it.
struct Item {
    EeInstruction in;
    EeOp op;
    Kind kind;
};

// What a block's instructions cost, worked out before it's compiled: the cycles through each,
// and what leaving it costs more by a taken branch or jump, or by a branch-likely that skips its
// delay slot. With a branch at the end, the costs at most come to 255 cycles.
struct Costs {
    std::vector<u32> through;
    u32 taken = 0;
    u32 skipped = 0;
    u32 most() const { return through.back() + std::max(taken, skipped); }
};

// The register an instruction writes, or none for one that only has other effects.
std::optional<u32> destination(EeOp op, EeInstruction in) {
    switch (op) {
    case EeOp::Sync:
    case EeOp::Cache:
    case EeOp::Pref:
    case EeOp::Mtsa: return std::nullopt;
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

// The front end of the JIT's IR (docs/jit-ir.md): a block's instructions as IR, for a back end for
// any host to compile.
class IrBuilder {
public:
    IrBuilder(VectorUnits* vector_units, std::deque<VuFields>& macro_fields)
        : vector_units_{vector_units}, macro_fields_{macro_fields} {}

    ir::Block build(u32 start, std::span<const Item> items, const Costs& costs) {
        costs_ = &costs;
        block_.operations.reserve(items.size() * 8);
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
            case Kind::Mmi: mmi(item, address, left, after); break;
            case Kind::Interpreted:
            case Kind::Last: interpret(item, address, left, after); break;
            case Kind::Branch:
                branch(item, items[i + 1], address, left, costs.through[i + 1]);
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
    ir::Args call_args(const Item& item, u32 address, u32 left, bool in_delay_slot) {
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

    // The loads and stores of part of a word or doubleword, up to or from the byte addressed,
    // as the interpreter's load_left() and the rest do them: the whole one it lies in is read,
    // and for a store written back.
    void unaligned(const Item& item, u32 address, u32 left, Pc pc, bool in_delay_slot) {
        const EeInstruction in = item.in;
        const u32 rt = in.rt();
        const EeOp op = item.op;
        const bool store = op == EeOp::Swl || op == EeOp::Swr || op == EeOp::Sdl || op == EeOp::Sdr;
        const bool doubleword =
            op == EeOp::Ldl || op == EeOp::Ldr || op == EeOp::Sdl || op == EeOp::Sdr;
        const bool to_left =
            op == EeOp::Lwl || op == EeOp::Ldl || op == EeOp::Swl || op == EeOp::Sdl;
        if (!store && rt == 0) {
            interpret(item, address, left, pc, in_delay_slot);
            return;
        }
        const u8 size = doubleword ? 8 : 4;
        const u64 ones = doubleword ? ~u64{0} : 0xFFFFFFFF;
        const u64 top = doubleword ? 56 : 24; // The shift that brings the low byte to the top

        begin(item, address, left, pc, in_delay_slot, reinterpret_cast<const void*>(&call_memory));
        const ir::Value at =
            binary(ir::Op::Add32, gpr32(in.rs()), constant(extended(in.signed_immediate())));
        const ir::Value shift =
            binary(ir::Op::Shl, binary(ir::Op::And, at, constant(size - 1)), constant(3));
        const ir::Value host =
            add({.op = ir::Op::HostAddr,
                 .size = size,
                 .sign = store,
                 .a = binary(ir::Op::And, at, constant(0xFFFFFFFF & ~u64{size - 1u}))});
        const ir::Value memory = add({.op = ir::Op::LoadHost, .size = size, .a = host});
        const ir::Value held = load(gpr_offset(rt), size);
        const ir::Value from_top = binary(ir::Op::Sub, constant(top), shift);
        if (store) {
            const ir::Value written = to_left ? binary(ir::Op::Shr, constant(ones), from_top)
                                              : binary(ir::Op::Shl, constant(ones), shift);
            const ir::Value value =
                to_left ? binary(ir::Op::Shr, held, from_top) : binary(ir::Op::Shl, held, shift);
            add({.op = ir::Op::StoreHost,
                 .size = size,
                 .a = host,
                 .b = binary(ir::Op::Or, value,
                             binary(ir::Op::And, memory, unary(ir::Op::Not, written)))});
        } else if (to_left) {
            const ir::Value kept =
                binary(ir::Op::And, held, binary(ir::Op::Shr, constant(ones >> 8), shift));
            const ir::Value merged =
                binary(ir::Op::Or, binary(ir::Op::Shl, memory, from_top), kept);
            set_gpr(rt, doubleword ? merged : unary(ir::Op::Sext32, merged));
        } else {
            const ir::Value kept = binary(
                ir::Op::And, held, unary(ir::Op::Not, binary(ir::Op::Shr, constant(ones), shift)));
            const ir::Value merged = binary(ir::Op::Or, binary(ir::Op::Shr, memory, shift), kept);
            if (doubleword) {
                set_gpr(rt, merged);
            } else {
                // Only a load of the whole word reaches the sign bit, so only that one extends
                // it; the others leave the register's upper word as it was.
                const ir::Value upper =
                    binary(ir::Op::And, load(gpr_offset(rt), 8), constant(0xFFFFFFFF00000000));
                set_gpr(rt, add({.op = ir::Op::Select,
                                 .a = shift,
                                 .b = binary(ir::Op::Or, upper, merged),
                                 .c = unary(ir::Op::Sext32, merged)}));
            }
        }
        end();
    }

    void memory(const Item& item, u32 address, u32 left, Pc pc, bool in_delay_slot = false) {
        const EeInstruction in = item.in;
        const u32 rs = in.rs();
        const u32 rt = in.rt();
        switch (item.op) {
        case EeOp::Lwl:
        case EeOp::Lwr:
        case EeOp::Ldl:
        case EeOp::Ldr:
        case EeOp::Swl:
        case EeOp::Swr:
        case EeOp::Sdl:
        case EeOp::Sdr: unaligned(item, address, left, pc, in_delay_slot); return;
        default: break;
        }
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
        if (move(item, address, left, pc, in_delay_slot)) {
            return;
        }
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
        // With fast floats, compiled as VU blocks compile it, on VU0's registers where they are,
        // nothing known to be in host form already; else, the function the interpreter runs.
        if (!exact_vu_floats()) {
            vu_ir::Builder vu{block_, vu_ir::shared_constants, &vector_units_->vu0().registers(),
                              counted_};
            vu_ir::ArithmeticCompiler arithmetic{vu, vu_ir::shared_constants};
            vu_ir::HostForm host_form;
            if (const auto compiled = vu_arithmetic_of(item.in.raw)) {
                arithmetic.compile(*compiled, host_form);
                end();
                return;
            }
            if (arithmetic.compile_other(item.in.raw)) {
                end();
                return;
            }
        }
        add({.op = ir::Op::Call,
             .size = 0,
             .call = reinterpret_cast<const void*>(op.run),
             .call_args = {{ArgKind::constant, reinterpret_cast<u64>(&vector_units_->vu0())},
                           {ArgKind::constant, reinterpret_cast<u64>(&fields)}}});
        end();
    }

    // VMOVE, VMR32 and VNOP, as execute_macro() does them, VF0 left as it is: VF[fs], its lanes
    // turned for VMR32, into VF[ft]'s lanes in DEST. Like the arithmetic, they wait while VU0
    // runs a microprogram, which the interpreter's way does.
    bool move(const Item& item, u32 address, u32 left, Pc pc, bool in_delay_slot) {
        constexpr u32 vmove = 0x33C;
        constexpr u32 vmr32 = 0x33D;
        constexpr u32 vnop = 0x2FF;
        const u32 code = item.in.raw & 0x7FF;
        if (vector_units_ == nullptr || (code != vmove && code != vmr32 && code != vnop)) {
            return false;
        }
        using ArgKind = ir::Arg::Kind;
        const auto pointer = [&](const void* at) {
            return add({.op = ir::Op::Const, .imm = reinterpret_cast<u64>(at)});
        };
        begin(item, address, left, pc, in_delay_slot, reinterpret_cast<const void*>(&call_macro));
        require(cop0::status_cu2);
        guard(add({.op = ir::Op::Call,
                   .call = reinterpret_cast<const void*>(&vu0_running),
                   .call_args = {{ArgKind::constant, reinterpret_cast<u64>(vector_units_)}}}));
        const u32 dest = bits(item.in.raw, 24, 21);
        const u32 ft = bits(item.in.raw, 20, 16);
        const u32 fs = bits(item.in.raw, 15, 11);
        if (code != vnop && ft != 0 && dest != 0) {
            auto& vf = vector_units_->vu0().registers().vf;
            ir::Value value = add({.op = ir::Op::VLoadHost, .a = pointer(vf[fs].data())});
            if (code == vmr32) {
                value = add({.op = ir::Op::VShuffle, .a = value, .imm = 0x39}); // Y, Z, W, X
            }
            const ir::Value target = pointer(vf[ft].data());
            if (dest != 0xF) {
                const ir::Value lanes =
                    add({.op = ir::Op::VLoadHost, .a = pointer(dest_lanes[dest].data())});
                const ir::Value kept = add({.op = ir::Op::VLoadHost, .a = target});
                value = add({.op = ir::Op::VOr,
                             .a = add({.op = ir::Op::VAnd, .a = value, .b = lanes}),
                             .b = add({.op = ir::Op::VAndNot, .a = kept, .b = lanes})});
            }
            add({.op = ir::Op::VStoreHost, .a = target, .b = value});
        }
        end();
        return true;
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

    void mmi(const Item& item, u32 address, u32 left, Pc pc, bool in_delay_slot = false) {
        using ArgKind = ir::Arg::Kind;
        begin(item, address, left, pc, in_delay_slot);
        multiplier_timing(item.in);
        add({.op = ir::Op::Call,
             .size = 0,
             .call = reinterpret_cast<const void*>(&call_mmi),
             .call_args = {
                 {ArgKind::state, 0},
                 {ArgKind::constant, u64{item.in.raw} | (u64{static_cast<u16>(item.op)} << 32)}}});
        end();
    }

    // What wait_for_multiplier() does, for an instruction that waits for nothing: to the
    // fallback if HI and LO or its pipe aren't ready by now.
    void multiplier_timing(EeInstruction in) {
        const ee_timing::Decoded d = ee_timing::decode(in.raw);
        const bool reads_hilo =
            std::ranges::find(d.sources, ee_timing::hilo_register) != d.sources.end();
        const u32 hilo_after = d.hilo_latency != 0                         ? d.hilo_latency
                               : d.destination == ee_timing::hilo_register ? d.latency
                                                                           : 0;
        if (!reads_hilo && d.multiplier == 0 && hilo_after == 0) {
            return;
        }
        const ir::Value now =
            binary(ir::Op::Add,
                   binary(ir::Op::Add, add({.op = ir::Op::Unreported}), load(stall_offset, 4)),
                   load(cycles_offset, 8));
        if (reads_hilo) {
            guard(binary(ir::Op::Gtu, load(hilo_ready_offset, 8), now));
        }
        if (d.multiplier != 0) {
            const s32 pipe = multiplier_free_offset(d.multiplier - 1u);
            guard(binary(ir::Op::Gtu, load(pipe, 8), now));
            store(pipe, binary(ir::Op::Add, now, constant(ee_timing::multiplier_busy)));
        }
        if (hilo_after != 0) {
            store(hilo_ready_offset, binary(ir::Op::Add, now, constant(hilo_after)));
        }
    }

    void checked(const Item& item, u32 address, u32 left, Pc pc, bool in_delay_slot = false) {
        const EeInstruction in = item.in;
        const bool cop2_move = item.op == EeOp::Qmfc2 || item.op == EeOp::Qmtc2 ||
                               item.op == EeOp::Cfc2 || item.op == EeOp::Ctc2;
        // CFC2 and CTC2 of a register with more to it than its value, as VPU_STAT, CMSAR1 and
        // FBRST, go to the interpreter.
        const bool control = item.op == EeOp::Cfc2 || item.op == EeOp::Ctc2;
        if (cop2_move &&
            (vector_units_ == nullptr ||
             (control && in.rd() >= 16 &&
              vector_units_->plain_control(in.rd(), item.op == EeOp::Ctc2) == nullptr))) {
            interpret(item, address, left, pc, in_delay_slot);
            return;
        }
        begin(item, address, left, pc, in_delay_slot);
        if (cop2_move) {
            require(cop0::status_cu2);
            if ((in.raw & 1) != 0) {
                // With their I bit, they wait for VU0's microprogram to end.
                guard(add({.op = ir::Op::Call,
                           .call = reinterpret_cast<const void*>(&vu0_running),
                           .call_args = {
                               {ir::Arg::Kind::constant, reinterpret_cast<u64>(vector_units_)}}}));
            }
        }
        switch (item.op) {
        case EeOp::Add:
        case EeOp::Sub:
        case EeOp::Dadd:
        case EeOp::Dsub: {
            // Overflow when the operands' signs, the second's inverted for a subtraction, agree
            // and the result's differs.
            const bool wide = item.op == EeOp::Dadd || item.op == EeOp::Dsub;
            const bool subtract = item.op == EeOp::Sub || item.op == EeOp::Dsub;
            const ir::Value a = wide ? gpr64(in.rs()) : gpr32(in.rs());
            const ir::Value b = wide ? gpr64(in.rt()) : gpr32(in.rt());
            const ir::Value result = binary(wide ? (subtract ? ir::Op::Sub : ir::Op::Add)
                                                 : (subtract ? ir::Op::Sub32 : ir::Op::Add32),
                                            a, b);
            const ir::Value signs = binary(ir::Op::Xor, a, b);
            const ir::Value overflow =
                binary(ir::Op::And, subtract ? signs : unary(ir::Op::Not, signs),
                       binary(ir::Op::Xor, a, result));
            guard(binary(ir::Op::And, overflow, constant(wide ? 1ull << 63 : 1ull << 31)));
            if (in.rd() != 0) {
                set_gpr(in.rd(), result);
            }
            break;
        }
        case EeOp::Qmfc2:
            if (in.rt() != 0) {
                add({.op = ir::Op::Copy16,
                     .a = constant(reinterpret_cast<u64>(
                         vector_units_->vu0().registers().vf[in.rd()].data())),
                     .b = add(
                         {.op = ir::Op::StateAddr, .imm = static_cast<u64>(gpr_offset(in.rt()))})});
            }
            break;
        case EeOp::Qmtc2:
            if (in.rd() != 0) {
                add({.op = ir::Op::Copy16,
                     .a = add(
                         {.op = ir::Op::StateAddr, .imm = static_cast<u64>(gpr_offset(in.rt()))}),
                     .b = constant(reinterpret_cast<u64>(
                         vector_units_->vu0().registers().vf[in.rd()].data()))});
            }
            break;
        case EeOp::Cfc2:
            if (in.rt() != 0) {
                VuRegisters& registers = vector_units_->vu0().registers();
                const bool integer = in.rd() < 16;
                const void* held = integer ? static_cast<const void*>(&registers.vi[in.rd()])
                                           : vector_units_->plain_control(in.rd(), false);
                set_gpr(in.rt(), add({.op = ir::Op::LoadHost,
                                      .size = static_cast<u8>(integer ? 2 : 4),
                                      .sign = !integer,
                                      .a = constant(reinterpret_cast<u64>(held))}));
            }
            break;
        case EeOp::Ctc2:
            if (in.rd() != 0) {
                VuRegisters& registers = vector_units_->vu0().registers();
                const bool integer = in.rd() < 16;
                const void* held = integer ? static_cast<const void*>(&registers.vi[in.rd()])
                                           : vector_units_->plain_control(in.rd(), true);
                add({.op = ir::Op::StoreHost,
                     .size = static_cast<u8>(integer ? 2 : 4),
                     .a = constant(reinterpret_cast<u64>(held)),
                     .b = gpr32(in.rt())});
            }
            break;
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
        case EeOp::Mfc0:
        case EeOp::Mtc0: {
            // Usable in the kernel's mode, or with CU0; the interpreter raises the exception.
            const ir::Value status = load(status_offset, 4);
            const auto clear = [&](u32 mask) {
                return binary(ir::Op::Eq, binary(ir::Op::And, status, constant(mask)), constant(0));
            };
            const ir::Value user = binary(
                ir::Op::And, clear(cop0::status_exl | cop0::status_erl),
                binary(ir::Op::Ne, binary(ir::Op::And, status, constant(ksu_mask)), constant(0)));
            guard(binary(ir::Op::And, user, clear(cop0::status_cu0)));
            const auto offset = static_cast<s32>(offsetof(EeState, cop0) + in.rd() * sizeof(u32));
            if (item.op == EeOp::Mtc0) {
                store(offset, gpr32(in.rt()), 4);
            } else if (in.rt() != 0) {
                set_gpr(in.rt(), unary(ir::Op::Sext32, load(offset, 4)));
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

    void branch(const Item& item, const Item& delay, u32 address, u32 left, u32 through_slot) {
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
            taken = binary(item.op == EeOp::Beq || item.op == EeOp::Beql ? ir::Op::Eq : ir::Op::Ne,
                           gpr64(in.rs()), gpr64(in.rt()));
            likely = item.op == EeOp::Beql || item.op == EeOp::Bnel;
            break;
        }
        case EeOp::Bc1f:
        case EeOp::Bc1t:
        case EeOp::Bc1fl:
        case EeOp::Bc1tl: {
            // With COP1 unusable the interpreter takes it, and the exception ends the block.
            begin(item, address, left, Pc::fixed(address + 4), false);
            require(cop0::status_cu1);
            end();
            const bool on_true = item.op == EeOp::Bc1t || item.op == EeOp::Bc1tl;
            taken = binary(on_true ? ir::Op::Ne : ir::Op::Eq,
                           binary(ir::Op::And, load(fcr31_offset, 4), constant(fcr31::condition)),
                           constant(0));
            likely = item.op == EeOp::Bc1fl || item.op == EeOp::Bc1tl;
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
            default: taken = binary(ir::Op::Ge, value, constant(0)); break;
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
            const ir::Op test = block_.operations[taken].op;
            const ir::Value first = block_.operations[taken].a;
            const ir::Value second = block_.operations[taken].b;
            const ir::Op inverse = test == ir::Op::Eq   ? ir::Op::Ne
                                   : test == ir::Op::Ne ? ir::Op::Eq
                                   : test == ir::Op::Lt ? ir::Op::Ge
                                                        : ir::Op::Lt;
            const ir::Value not_taken = binary(inverse, first, second);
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
        case Kind::Mmi: mmi(delay, address + 4, 0, target, true); break;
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
        if (destination(op, in) == 0u) {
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
        case EeOp::Mfsa: set_gpr(rd, load(sa_offset, 8)); break;
        case EeOp::Mtsa: store(sa_offset, gpr64(rs)); break;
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
Costs block_costs(u32 start, std::span<const Item> items, bool unit) {
    Costs costs;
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
                      : slot ? ee_timing::Flow::Slot
                             : ee_timing::Flow::Sequential);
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

} // namespace

EeJit::EeJit(Bus& bus, VectorUnits* vector_units)
    : bus_{bus}, vector_units_{vector_units}, interpreter_{bus, vector_units}, code_{code_size} {
    interpreter_.skip_poll_loops(true); // The JIT is the playable emulator's
    write_trampoline();
    forget_recent();

    bus_.on_watched_write = [this](u32 address, unsigned bytes) { watched_write(address, bytes); };
}

EeJit::~EeJit() {
    bus_.on_watched_write = nullptr;
    for (const auto& [page, record] : code_pages_) {
        bus_.unwatch(page << page_bits);
    }
}

// The way in and out of blocks. It saves what the ABI asks a callee to keep, then jumps to the
// block, which jumps back to the exit with the cycles it hasn't reported in RAX.
ir::EvalContext EeJit::eval_context(EeState& state) {
    return {reinterpret_cast<u8*>(&state),
            this,
            reinterpret_cast<const u8*>(fast_pages_),
            pc_offset,
            next_pc_offset,
            load_table_offset,
            store_table_offset,
            page_bits,
            static_cast<u32>(fast_page_entries)};
}

void EeJit::write_trampoline() {
    // The routines blocks run inside of and exit through, for the host.
    const EeLinkCheck check{
        static_cast<s32>(offsetof(ChainLink, entry)),
        static_cast<s32>(offsetof(ChainLink, epoch)),
        static_cast<s32>(offsetof(ChainLink, length)),
        static_cast<s32>(offsetof(ChainLink, cycles)),
        static_cast<s32>(offsetof(ChainLink, pc)),
        &link_epoch_,
        interpreter_.remaining_cycles_address(),
        counting_links_ ? &blocks_linked_ : nullptr,
        counting_links_ ? &instructions_in_blocks_ : nullptr,
        static_cast<s32>(offsetof(EeState, cop0) + cop0::count * sizeof(u32)),
        static_cast<s32>(offsetof(EeState, cop0) + cop0::compare * sizeof(u32)),
    };
    const EeRoutines at =
        assemble_ee_routines(code_.all(), check, reinterpret_cast<const void*>(&call_chain));
    enter_ =
        reinterpret_cast<u64 (*)(EeState*, EeJit*, const u8*, FastPages*)>(code_.data() + at.enter);
    exit_ = code_.data() + at.exit;
    link_checks_ = {code_.data() + at.link_checks[0], code_.data() + at.link_checks[1]};
    unlinked_ = code_.data() + at.unlinked;
    note_compiled_code(code_.data(), at.size, "ee routines", 0);
    code_.start_blocks(at.size);

    ir_runtime_.emplace(
        ir::Runtime{pc_offset, next_pc_offset, load_table_offset, store_table_offset, page_bits,
                    static_cast<u32>(fast_page_entries), exit_, link_checks_, unlinked_,
                    [this] { return reinterpret_cast<u64>(&chain_links_.emplace_back()); }});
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
    code_.forget();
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
    if (key == link_key_) {
        return;
    }
    if (key.tlb != link_key_.tlb || key.forgotten != link_key_.forgotten ||
        key.unlinked != link_key_.unlinked) {
        ++link_generation_;
    }
    link_key_ = key;
    // Code moves between a few contexts all the time, as exceptions come and go, and links made
    // in one hold again on coming back to it, so the context is part of the epoch.
    link_epoch_ = link_generation_ << 16 | key.context;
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
    if (!code_.fits(largest_block_code)) {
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
            if (!code_.fits(largest_block_code)) {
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
    std::vector<Item> items;
    const u32 words_left = words_per_page - (physical_start & page_offset_mask) / 4;
    const auto fetch = [&](u32 index) {
        u32 raw;
        std::memcpy(&raw, host + index * 4, sizeof(raw));
        const EeInstruction in{raw};
        const EeOp op = decode_ee(in);
        Kind kind = classify(op, in, virtual_start + index * 4);
        if (!fpu_branches_ &&
            (op == EeOp::Bc1f || op == EeOp::Bc1t || op == EeOp::Bc1fl || op == EeOp::Bc1tl)) {
            kind = Kind::Last;
        }
        return Item{in, op, kind};
    };

    End end = End::Longest;
    u16 end_op = 0;
    for (u32 i = 0; i < most && i < words_left; ++i) {
        const Item item = fetch(i);
        if (item.kind == Kind::Branch) {
            // The delay slot must be on the same page, within the length, and something a block
            // can run there.
            end = End::BranchAlone;
            end_op = static_cast<u16>(item.op);
            if (i + 1 < words_left && i + 1 < most) {
                const Item delay = fetch(i + 1);
                if (delay.kind == Kind::Native || delay.kind == Kind::Memory ||
                    delay.kind == Kind::Checked || delay.kind == Kind::Macro ||
                    delay.kind == Kind::Fpu || delay.kind == Kind::Mmi ||
                    delay.kind == Kind::Interpreted) {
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
    Costs costs = block_costs(virtual_start, items, unit_costs_);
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

    if (!items.empty()) {
        const ir::Block block_ir =
            IrBuilder{vector_units_, macro_fields_}.build(virtual_start, items, costs);
        if (evaluate_ir_) {
            // Nothing to run, but it has to look compiled: run() evaluates it instead.
            block->code = code_.blocks_start();
            block->ir = std::make_unique<const ir::Block>(block_ir);
        } else if (const auto placed = ir_backend_.compile(block_ir, *ir_runtime_,
                                                           code_.room(largest_block_code))) {
            block->code = code_.place(placed->size);
            block->linked = block->code + placed->linked_entry;
            note_compiled_code(block->code, placed->size, "ee", virtual_start);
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
    // Every store a block compiles, the FPU's and COP2's included, so that its page goes in the
    // table for stores: missing from here, SWC1 and SQC2 took this way every time.
    const bool store = op == EeOp::Sb || op == EeOp::Sh || op == EeOp::Sw || op == EeOp::Sd ||
                       op == EeOp::Sq || op == EeOp::Swc1 || op == EeOp::Sqc2 || op == EeOp::Swl ||
                       op == EeOp::Swr || op == EeOp::Sdl || op == EeOp::Sdr;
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
        {counting_links_ ? "blocks run" : "blocks run, but for those linked straight on",
         blocks_run_ + blocks_linked_},
        {"of them chained from the last", blocks_chained_},
        {counting_links_ ? "of them linked straight on"
                         : "of them linked straight on (set PS2EMU_JIT_COUNTS to count)",
         blocks_linked_},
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
            counts.emplace_back(
                count_names_.emplace_back(std::format("called from a block: {}", name)),
                called_[op]);
        }
        if (slow_memory_[op] != 0) {
            counts.emplace_back(
                count_names_.emplace_back(std::format("slow memory access: {}", name)),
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
            det_log::note(det_log::ee_run, state.cycles * ticks_per_ee_cycle, state.pc, 1,
                          cut_short ? 1 : 0, 0);
            interpreter_.step_counted(state);
            continue;
        }

        ++blocks_run_;
        instructions_in_blocks_ += block->length;
        det_log::note(det_log::ee_run, state.cycles * ticks_per_ee_cycle, block->virtual_start,
                      block->length, block->cycles, 1);
        count_end(*block);
        choose_fast_pages(state);
        check_link_epoch(state);
        const u64 unsynced = block->ir ? ir::evaluate(*block->ir, eval_context(state))
                                       : enter_(&state, this, block->code, fast_pages_);
        interpreter_.spend(state, static_cast<u32>(unsynced));
    }
    return interpreter_.take_elapsed_cycles();
}
