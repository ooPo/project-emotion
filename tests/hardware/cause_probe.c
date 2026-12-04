// What the EE's Cause register holds at each kind of exception on a real PS2: the exception's
// code, BD in a branch's delay slot, and above all CE, bits 28 and 29, which the manual gives a
// meaning only for a coprocessor that's unusable. Loaded through ps2link, it prints its answers a
// line each, "cause: <what> cause <Cause>" and "cause: <what> status <Status>", for
// scripts/fpu-probe --set cause to compare with the emulator's.
//
// The kernel is asked to send the exceptions here (SetVCommonHandler, and SetVTLBRefillHandler
// for a TLB miss), to a handler that keeps Cause and Status as it finds them and returns to the
// address the test left for it. Each coprocessor is made unusable in turn, and after each, and
// between the other kinds, comes a plain BREAK, to see what of CE stays.

#include <kernel.h>
#include <stdio.h>
#include <tamtypes.h>

// What the handler keeps, and where it's to return to.
struct Seen {
    u32 cause, status, epc, resume;
    u64 kept[2];
    u32 count;
} seen __attribute__((aligned(16)));

// Entered in kernel mode with the exception level set and every register the program's but k0.
// It begins with two instructions that do nothing, as PS2SDK's own handlers do.
void on_exception(void);
asm(".set push\n.set noreorder\n.set noat\n.text\n.align 4\n.globl on_exception\n"
    "on_exception:\n"
    "nop\nnop\n"
    "lui $26, %hi(seen)\naddiu $26, $26, %lo(seen)\n"
    "sd $8, 16($26)\n"
    "mfc0 $8, $13\nsw $8, 0($26)\n"
    "mfc0 $8, $12\nsw $8, 4($26)\n"
    "mfc0 $8, $14\nsw $8, 8($26)\n"
    "lw $8, 32($26)\naddiu $8, $8, 1\nsw $8, 32($26)\n"
    "lw $8, 12($26)\nmtc0 $8, $14\nsync.p\n"
    "ld $8, 16($26)\n"
    "eret\nnop\n.set pop\n");

static u32 read_cause(void) {
    u32 value;
    asm volatile("mfc0 %0, $13" : "=r"(value));
    return value;
}

static u32 read_status(void) {
    u32 value;
    asm volatile("mfc0 %0, $12" : "=r"(value));
    return value;
}

static void write_status(u32 value) {
    asm volatile("mtc0 %0, $12\nsync.p" : : "r"(value));
}

// Runs `code`, which raises an exception, with the handler told to return to just after it.
#define RAISE(code)                                                                                \
    asm volatile(".set push\n.set noreorder\n"                                                     \
                 "lui $8, %%hi(1f)\naddiu $8, $8, %%lo(1f)\n"                                      \
                 "lui $9, %%hi(seen)\nsw $8, %%lo(seen)+12($9)\n" code "\nnop\n1:\n.set pop"       \
                 :                                                                                 \
                 :                                                                                 \
                 : "$8", "$9", "$10", "memory")

// What of Cause isn't printed, being the console's history and not this program's: the
// interrupts' bits, which come and go; BD2 and EXC2, which the last second-level exception
// left; and CE, until this program has made a coprocessor unusable itself. A console just reset
// has BD2 and both bits of CE set and EXC2 clear (docs/hardware/ee-hardware.md).
static u32 hidden = 0x7007FF00;

static void report(const char* what, u32 before) {
    if (seen.count == before) {
        printf("cause: %s cause nothing-raised\n", what);
    } else {
        printf("cause: %s cause %08x\n", what, (unsigned)(seen.cause & ~hidden));
        printf("cause: %s status %08x\n", what, (unsigned)seen.status);
    }
}

static void a_break(const char* what) {
    const u32 before = seen.count;
    RAISE("break");
    report(what, before);
}

int main(void) {
    printf("cause: starting\n");
    printf("cause: at-start cause %08x\n", (unsigned)(read_cause() & ~hidden));
    printf("cause: at-start status %08x\n", (unsigned)read_status());

    // Not interrupts (0) or syscalls (8). TLB modified and the misses have their own table too.
    static const int causes[] = {4, 5, 6, 7, 9, 10, 11, 12, 13};
    for (int i = 1; i <= 3; ++i) {
        SetVTLBRefillHandler(i, on_exception);
        SetVCommonHandler(i, on_exception);
    }
    for (unsigned i = 0; i < sizeof(causes) / sizeof(causes[0]); ++i) {
        SetVCommonHandler(causes[i], on_exception);
    }
    FlushCache(0);
    FlushCache(2);

    const u32 status = read_status();
    u32 before;

    a_break("break");
    before = seen.count;
    RAISE("beq $0, $0, 1f\nbreak"); // In a taken branch's delay slot
    report("break-in-delay-slot", before);
    a_break("break-after-that");

    before = seen.count;
    RAISE("teq $0, $0");
    report("trap", before);
    before = seen.count;
    RAISE("lui $10, 0x7FFF\nadd $10, $10, $10");
    report("overflow", before);
    before = seen.count;
    RAISE(".word 0x00000001"); // SPECIAL's function 1, which the R5900 has nothing for
    report("reserved-instruction", before);
    before = seen.count;
    RAISE("li $10, 0x00100001\nlw $10, 0($10)");
    report("address-error-load", before);
    before = seen.count;
    RAISE("li $10, 0x00100001\nsw $0, 0($10)");
    report("address-error-store", before);
    before = seen.count;
    RAISE("lw $10, 4($0)");
    report("tlb-miss-load", before);
    a_break("break-after-tlb-miss");
    before = seen.count;
    RAISE("sw $0, 4($0)");
    report("tlb-miss-store", before);

    // Each coprocessor unusable in turn, by its bit of Status, and a BREAK after each.
    write_status(status & ~(1u << 29));
    before = seen.count;
    RAISE("add.s $f0, $f0, $f0");
    write_status(status);
    hidden = 0x4007FF00; // CE is this program's from here
    report("cop1-unusable", before);
    a_break("break-after-cop1");

    write_status(status & ~(1u << 30));
    before = seen.count;
    RAISE("cfc2 $10, $29");
    write_status(status);
    report("cop2-unusable", before);
    a_break("break-after-cop2");

    before = seen.count;
    RAISE(".word 0x4C000000"); // COP3's opcode, which the R5900 has no coprocessor for
    report("cop3", before);
    a_break("break-after-cop3");

    write_status(status & ~(1u << 29));
    before = seen.count;
    RAISE("add.s $f0, $f0, $f0");
    write_status(status);
    report("cop1-unusable-again", before);
    before = seen.count;
    RAISE("lw $10, 4($0)");
    report("tlb-miss-after-cop1", before);
    before = seen.count;
    RAISE("teq $0, $0");
    report("trap-after-cop1", before);

    printf("cause: at-end cause %08x\n", (unsigned)(read_cause() & ~hidden));
    printf("cause: at-end status %08x\n", (unsigned)read_status());
    printf("cause_probe finished: ok\n");
    SleepThread();
    return 0;
}
