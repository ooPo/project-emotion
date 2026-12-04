// The EE's breakpoint registers on a real PS2: BPC, IAB and IABM for an instruction's address,
// DAB and DABM for a load's or a store's, DVB and DVBM for the value. What raises the exception,
// in which mode, where it returns to, and what Cause, Status and BPC hold when it's taken.
// Loaded through ps2link, it prints its answers a line each, "bp: <test> <what> <value>", for
// scripts/fpu-probe --set breakpoints to compare with the emulator's.
//
// The exception is of the second level: it goes to the vector at 0x80000100 with ERL set and
// the return address in ErrorEPC. The kernel's six instructions there are kept, a jump to
// on_breakpoint put in their place, and put back at the end. on_breakpoint keeps what it finds,
// turns every breakpoint off, and returns to where the exception came from, so the instruction
// that was stopped runs: a breakpoint left on would stop it again for ever. It's reached, and
// reaches its data, through KSEG0: with ERL set KUSEG is unmapped and uncached.
//
// Every target is a few instructions that count in $10 and $11, called with both at zero, so
// what had run when the exception came shows in them.

#include <kernel.h>
#include <stdio.h>
#include <tamtypes.h>

#define IAE (1u << 31)
#define DRE (1u << 30)
#define DWE (1u << 29)
#define DVE (1u << 28)
#define IUE (1u << 26)
#define ISE (1u << 25)
#define IKE (1u << 24)
#define IXE (1u << 23)
#define DUE (1u << 21)
#define DSE (1u << 20)
#define DKE (1u << 19)
#define DXE (1u << 18)
#define ITE (1u << 17)
#define DTE (1u << 16)
#define BED (1u << 15)

// What the handler keeps.
struct Seen {
    u32 cause, status, error_epc, bpc; // 0
    u32 epc, count, word, pad;         // 16
    u64 t0, r10, r11, pad2;            // 32
} seen __attribute__((aligned(64)));

// The word the data breakpoints watch, with room for a quadword, and what a target left.
u32 data[8] __attribute__((aligned(64)));
u32 left10, left11;

void on_breakpoint(void);
asm(".set push\n.set noreorder\n.set noat\n.text\n.align 6\n.globl on_breakpoint\n"
    "on_breakpoint:\n"
    "lui $26, %hi(seen)\naddiu $26, $26, %lo(seen)\nlui $27, 0x8000\nor $26, $26, $27\n"
    "sd $8, 32($26)\nsd $10, 40($26)\nsd $11, 48($26)\n"
    "mfc0 $8, $13\nsw $8, 0($26)\n"
    "mfc0 $8, $12\nsw $8, 4($26)\n"
    "mfc0 $8, $30\nsw $8, 8($26)\n"
    "mfbpc $8\nsw $8, 12($26)\n"
    "mfc0 $8, $14\nsw $8, 16($26)\n"
    "lw $8, 20($26)\naddiu $8, $8, 1\nsw $8, 20($26)\n"
    "lui $8, %hi(data)\naddiu $8, $8, %lo(data)\nor $8, $8, $27\nlw $8, 0($8)\nsw $8, 24($26)\n"
    "ori $8, $0, 0x8000\nmtbpc $8\nsync.p\n"
    "ld $8, 32($26)\n"
    "eret\nnop\n.set pop\n");

// The targets. $4 is the data's address and $5 a value to store.
void t_three(void), t_three_1(void), t_delay(void), t_delay_slot(void), t_block(void);
void t_lw(void), t_sw(void), t_lb1(void), t_sb1(void), t_lh2(void), t_ld(void), t_sd(void);
void t_lw4(void), t_lq(void), t_sq(void), t_lw_slot(void), t_lw_slot_branch(void), t_lwl(void);
#define SLED                                                                                       \
    "addiu $11, $11, 1\n addiu $11, $11, 1\n addiu $11, $11, 1\n addiu $11, $11, 1\n"              \
    "addiu $11, $11, 1\n addiu $11, $11, 1\n addiu $11, $11, 1\n addiu $11, $11, 1\n"
#define TARGET(name, body) ".align 4\n.globl " #name "\n" #name ":\n" body "\n" SLED "jr $31\nnop\n"
asm(".set push\n.set noreorder\n.set noat\n.text\n"
    ".align 4\n.globl t_three\n.globl t_three_1\n"
    "t_three:\naddiu $10, $10, 1\nt_three_1:\naddiu $10, $10, 1\naddiu $10, $10, 1\njr $31\nnop\n"
    ".align 4\n.globl t_delay\n.globl t_delay_slot\n"
    "t_delay:\nbeq $0, $0, 1f\nt_delay_slot:\naddiu $10, $10, 1\naddiu $10, $10, 16\n"
    "1:\njr $31\nnop\n"
    ".align 4\n.globl t_block\n"
    "t_block:\naddiu $10, $10, 1\naddiu $10, $10, 1\naddiu $10, $10, 1\naddiu $10, $10, 1\n"
    "addiu $10, $10, 1\naddiu $10, $10, 1\njr $31\nnop\n" TARGET(t_lw, "lw $10, 0($4)")
        TARGET(t_sw, "sw $5, 0($4)") TARGET(t_lb1, "lb $10, 1($4)") TARGET(t_sb1, "sb $5, 1($4)")
            TARGET(t_lh2, "lh $10, 2($4)") TARGET(t_ld, "ld $10, 0($4)")
                TARGET(t_sd, "sd $5, 0($4)") TARGET(t_lw4, "lw $10, 4($4)")
                    TARGET(t_lq, "lq $10, 0($4)") TARGET(t_sq, "sq $5, 0($4)") TARGET(
                        t_lwl,
                        "lwl $10, 3($4)") ".align 4\n.globl t_lw_slot\n.globl t_lw_slot_branch\n"
                                          "t_lw_slot:\naddiu $11, $11, 1\nt_lw_slot_branch:\nbeq "
                                          "$0, $0, 1f\nlw $10, 0($4)\n"
                                          "addiu $11, $11, 16\n1:\n" SLED "jr $31\nnop\n"
                                          // call_target(function, a0, a1): calls it with $10 and
                                          // $11 at zero and keeps what it left.
                                          ".align 4\n.globl call_target\ncall_target:\n"
                                          "addiu $29, $29, -16\nsd $31, 0($29)\n"
                                          "move $25, $4\nmove $4, $5\nmove $5, $6\nmove $10, "
                                          "$0\nmove $11, $0\n"
                                          "jalr $25\nnop\n"
                                          "lui $8, %hi(left10)\nsw $10, %lo(left10)($8)\nlui $8, "
                                          "%hi(left11)\nsw $11, %lo(left11)($8)\n"
                                          "ld $31, 0($29)\njr $31\naddiu $29, $29, 16\n.set pop\n");
void call_target(void (*function)(void), u32 a0, u32 a1);

// The six registers, set in kernel mode with every breakpoint off while they change.
static void arm(u32 control, u32 iab, u32 iabm, u32 dab, u32 dabm, u32 dvb, u32 dvbm) {
    DI();
    ee_kmode_enter();
    asm volatile("mtbpc %0\nsync.p\nmtiab %1\nmtiabm %2\nmtdab %3\nmtdabm %4\nmtdvb %5\n"
                 "mtdvbm %6\nsync.p\nmtbpc %7\nsync.p"
                 :
                 : "r"(BED), "r"(iab), "r"(iabm), "r"(dab), "r"(dabm), "r"(dvb), "r"(dvbm),
                   "r"(control));
    ee_kmode_exit();
    EI();
}

static u32 read_bpc(void) {
    u32 value;
    DI();
    ee_kmode_enter();
    asm volatile("mfbpc %0" : "=r"(value));
    ee_kmode_exit();
    EI();
    return value;
}

static void disarm(void) {
    arm(BED, 0, 0, 0, 0, 0, 0);
}

// Runs a target and prints what came of it. `base` is the address ErrorEPC is given from.
static void run(const char* name, void (*target)(void), void (*base)(void), u32 value, int kernel) {
    const u32 before = seen.count;
    seen.error_epc = seen.cause = seen.status = seen.bpc = 0;
    if (kernel) {
        DI();
        ee_kmode_enter();
        call_target(target, (u32)data, value);
        ee_kmode_exit();
        EI();
    } else {
        call_target(target, (u32)data, value);
    }
    const u32 after = read_bpc();
    disarm();
    printf("bp: %s raised %u\n", name, (unsigned)(seen.count - before));
    if (seen.count != before) {
        // Without the interrupts' bits, which come and go, and CE, which is whatever the last
        // unusable coprocessor left, in this program or one before it.
        printf("bp: %s cause %08x\n", name, (unsigned)(seen.cause & ~0x3000FF00u));
        printf("bp: %s status %08x\n", name, (unsigned)seen.status);
        printf("bp: %s return %d\n", name, (int)(seen.error_epc - (u32)base));
        printf("bp: %s bpc %08x\n", name, (unsigned)seen.bpc);
        printf("bp: %s r10-then %08x\n", name, (unsigned)seen.r10);
        printf("bp: %s r11-then %u\n", name, (unsigned)seen.r11);
        printf("bp: %s word-then %08x\n", name, (unsigned)seen.word);
    }
    printf("bp: %s bpc-after %08x\n", name, (unsigned)after);
    printf("bp: %s r10 %08x\n", name, (unsigned)left10);
    printf("bp: %s r11 %u\n", name, (unsigned)left11);
    printf("bp: %s word %08x\n", name, (unsigned)data[0]);
}

static void fill(void) {
    data[0] = 0x11223344;
    data[1] = 0x55667788;
    data[2] = 0x99AABBCC;
    data[3] = 0xDDEEFF00;
}

int main(void) {
    printf("bp: starting\n");

    // The kernel's vector for the second level, kept, and a jump to on_breakpoint in its place.
    volatile u32* const vector = (volatile u32*)0x80000100;
    const u32 to = (u32)on_breakpoint | 0x80000000;
    u32 kept[6];
    DI();
    ee_kmode_enter();
    for (int i = 0; i < 6; ++i) {
        kept[i] = vector[i];
    }
    asm volatile("mtbpc %0\nsync.p" : : "r"(BED));
    vector[0] = vector[1] = 0;
    vector[2] = 0x3C1A0000 | to >> 16;      // lui k0
    vector[3] = 0x375A0000 | (to & 0xFFFF); // ori k0, k0
    vector[4] = 0x03400008;                 // jr k0
    vector[5] = 0;
    ee_kmode_exit();
    EI();
    FlushCache(0);
    FlushCache(2);
    printf("bp: at-start bpc %08x\n", (unsigned)read_bpc());

    const u32 all = 0xFFFFFFFF;
    const u32 insn = IAE | IUE | ITE;

    // An instruction's address.
    fill();
    arm(insn, (u32)t_three_1, all, 0, 0, 0, 0);
    run("insn", t_three, t_three, 0, 0);
    arm(IAE | IUE, (u32)t_three_1, all, 0, 0, 0, 0);
    run("insn-no-trigger", t_three, t_three, 0, 0);
    arm(insn | BED, (u32)t_three_1, all, 0, 0, 0, 0);
    run("insn-bed", t_three, t_three, 0, 0);
    arm(IAE | ITE, (u32)t_three_1, all, 0, 0, 0, 0);
    run("insn-no-mode", t_three, t_three, 0, 0);
    arm(IAE | IKE | ITE, (u32)t_three_1, all, 0, 0, 0, 0);
    run("insn-kernel-only-in-user", t_three, t_three, 0, 0);
    arm(IAE | ISE | ITE, (u32)t_three_1, all, 0, 0, 0, 0);
    run("insn-supervisor-only-in-user", t_three, t_three, 0, 0);
    arm(IAE | IXE | ITE, (u32)t_three_1, all, 0, 0, 0, 0);
    run("insn-exl-only-in-user", t_three, t_three, 0, 0);
    arm(insn, (u32)t_three_1, all, 0, 0, 0, 0);
    run("insn-user-only-in-kernel", t_three, t_three, 0, 1);
    arm(IAE | IKE | ITE, (u32)t_three_1, all, 0, 0, 0, 0);
    run("insn-kernel-in-kernel", t_three, t_three, 0, 1);
    arm(insn, (u32)t_block + 8, 0xFFFFFFF0, 0, 0, 0, 0);
    run("insn-mask-16", t_block, t_block, 0, 0);
    arm(insn, ~(u32)t_three_1, 0, 0, 0, 0, 0);
    run("insn-mask-none", t_three, t_three, 0, 0);
    arm(insn, (u32)t_three_1 + 2, all, 0, 0, 0, 0);
    run("insn-address-plus-2", t_three, t_three, 0, 0);
    arm(insn, (u32)t_delay_slot, all, 0, 0, 0, 0);
    run("insn-in-delay-slot", t_delay, t_delay, 0, 0);
    arm(insn, (u32)t_delay, all, 0, 0, 0, 0);
    run("insn-on-branch", t_delay, t_delay, 0, 0);

    // A load's or a store's address.
    const u32 loads = DRE | DUE | DTE, stores = DWE | DUE | DTE;
    const u32 at = (u32)data;
    arm(loads, 0, 0, at, all, 0, 0);
    run("load", t_lw, t_lw, 0, 0);
    arm(stores, 0, 0, at, all, 0, 0);
    run("store", t_sw, t_sw, 0xCAFE0001, 0);
    fill();
    arm(stores, 0, 0, at, all, 0, 0);
    run("load-with-stores-on", t_lw, t_lw, 0, 0);
    arm(loads, 0, 0, at, all, 0, 0);
    run("store-with-loads-on", t_sw, t_sw, 0xCAFE0002, 0);
    fill();
    arm(loads | DWE, 0, 0, at, all, 0, 0);
    run("load-with-both-on", t_lw, t_lw, 0, 0);
    arm(DRE | DUE, 0, 0, at, all, 0, 0);
    run("load-no-trigger", t_lw, t_lw, 0, 0);
    arm(DRE | DTE, 0, 0, at, all, 0, 0);
    run("load-no-mode", t_lw, t_lw, 0, 0);
    arm(loads | BED, 0, 0, at, all, 0, 0);
    run("load-bed", t_lw, t_lw, 0, 0);
    arm(loads, 0, 0, at, all, 0, 0);
    run("load-user-only-in-kernel", t_lw, t_lw, 0, 1);
    arm(DRE | DKE | DTE, 0, 0, at, all, 0, 0);
    run("load-kernel-in-kernel", t_lw, t_lw, 0, 1);
    arm(loads, 0, 0, at, all, 0, 0);
    run("load-next-word", t_lw4, t_lw4, 0, 0);
    arm(loads, 0, 0, at, all, 0, 0);
    run("load-byte-1", t_lb1, t_lb1, 0, 0);
    arm(loads, 0, 0, at + 1, all, 0, 0);
    run("load-byte-1-exact", t_lb1, t_lb1, 0, 0);
    arm(loads, 0, 0, at, 0xFFFFFFFC, 0, 0);
    run("load-byte-1-mask-4", t_lb1, t_lb1, 0, 0);
    arm(loads, 0, 0, at + 3, all, 0, 0);
    run("load-half-2-watching-3", t_lh2, t_lh2, 0, 0);
    arm(loads, 0, 0, at + 4, all, 0, 0);
    run("load-double-watching-4", t_ld, t_ld, 0, 0);
    arm(loads, 0, 0, at + 8, all, 0, 0);
    run("load-quad-watching-8", t_lq, t_lq, 0, 0);
    arm(loads, 0, 0, at, all, 0, 0);
    run("load-left-3", t_lwl, t_lwl, 0, 0);
    arm(loads, 0, 0, at + 3, all, 0, 0);
    run("load-left-3-watching-3", t_lwl, t_lwl, 0, 0);
    arm(stores, 0, 0, at + 1, all, 0, 0);
    run("store-byte-1-exact", t_sb1, t_sb1, 0xEE, 0);
    fill();
    arm(stores, 0, 0, at + 4, all, 0, 0);
    run("store-double-watching-4", t_sd, t_sd, 0xCAFE0003, 0);
    fill();
    arm(stores, 0, 0, at + 12, all, 0, 0);
    run("store-quad-watching-12", t_sq, t_sq, 0xCAFE0004, 0);
    fill();
    arm(loads, 0, 0, at, all, 0, 0);
    run("load-in-delay-slot", t_lw_slot, t_lw_slot, 0, 0);
    arm(loads | insn, (u32)t_lw, all, at, all, 0, 0);
    run("load-and-insn-together", t_lw, t_lw, 0, 0);

    // A value, with the address.
    const u32 value_loads = loads | DVE, value_stores = stores | DVE;
    arm(value_stores, 0, 0, at, all, 0xCAFE0005, all);
    run("store-value", t_sw, t_sw, 0xCAFE0005, 0);
    fill();
    arm(value_stores, 0, 0, at, all, 0xCAFE0005, all);
    run("store-other-value", t_sw, t_sw, 0xCAFE0006, 0);
    fill();
    arm(value_stores, 0, 0, at, all, 0xCAFE0000, 0xFFFF0000);
    run("store-value-masked", t_sw, t_sw, 0xCAFE0007, 0);
    fill();
    arm(value_stores, 0, 0, at + 4, all, 0xCAFE0008, all);
    run("store-value-other-address", t_sw, t_sw, 0xCAFE0008, 0);
    fill();
    arm(value_loads, 0, 0, at, all, 0x11223344, all);
    run("load-value", t_lw, t_lw, 0, 0);
    arm(value_loads, 0, 0, at, all, 0x11223345, all);
    run("load-other-value", t_lw, t_lw, 0, 0);
    arm(value_loads, 0, 0, at, all, 0x11220000, 0xFFFF0000);
    run("load-value-masked", t_lw, t_lw, 0, 0);
    arm(value_loads, 0, 0, at, all, 0x11223344, all);
    run("load-value-in-delay-slot", t_lw_slot, t_lw_slot, 0, 0);
    arm(value_loads, 0, 0, at, 0xFFFFFFFC, 0x00000033, all);
    run("load-byte-value", t_lb1, t_lb1, 0, 0);
    arm(value_loads, 0, 0, at, 0xFFFFFFFC, 0x11223344, all);
    run("load-byte-value-of-word", t_lb1, t_lb1, 0, 0);
    arm(value_stores, 0, 0, at, 0xFFFFFFFC, 0x000000EE, all);
    run("store-byte-value", t_sb1, t_sb1, 0xEE, 0);
    fill();
    arm(value_loads, 0, 0, at, all, 0x11223344, all);
    run("load-double-value", t_ld, t_ld, 0, 0);

    // The kernel's vector back as it was.
    DI();
    ee_kmode_enter();
    asm volatile("mtbpc %0\nsync.p" : : "r"(BED));
    for (int i = 0; i < 6; ++i) {
        vector[i] = kept[i];
    }
    ee_kmode_exit();
    EI();
    FlushCache(0);
    FlushCache(2);

    printf("breakpoint_probe finished: ok\n");
    SleepThread();
    return 0;
}
