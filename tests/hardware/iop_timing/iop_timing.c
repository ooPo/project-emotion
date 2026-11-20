// Times the IOP's own work on a real PS2 with one of its 32-bit timers counting the IOP's clock:
// its pipeline, its instruction cache, its memory and its registers. An IOP module, loaded by
// iop_timing_loader.c from host:; scripts/iop-timing runs the pair on the console and in the
// emulator and compares what each prints.
//
// Each test is a loop whose body is one instruction, or a short group, written 16 times, so the
// loop's own three instructions (addiu, bnez and its delay slot) are a small share. A test runs
// 8 times with interrupts off and keeps its fastest. Each line printed is
//   iop_timing: <test> <instructions timed, the loop's own left out> <fastest cycles>
// and scripts/iop-timing works out cycles per instruction.
//
// The IOP is an R3000: a load's result isn't ready for the next instruction, so bodies that use
// one put a NOP between. Everything here only reads the IOP's registers, never writes them, apart
// from the timer the kernel's timer manager hands out.

#include "irx_imports.h"

#define REPEATS 8
#define UNCACHED 0xA0000000 // KSEG1: main memory without the instruction cache
#define SCRATCHPAD 0x1F800000
#define SYSCLOCK 1

static volatile u32* counter; // The timer's count register

static u32 best;

static void report(const char* name, int body, u32 rounds) {
    printf("iop_timing: %s %u %u\n", name, (unsigned)(body * 16 * rounds), (unsigned)best);
}

// A loop of `rounds` rounds of `body` written 16 times, with `setup` before the timer is read.
// %[a] is a register holding `arg` that a body may use; $8 to $11 are free.
#define TEST(name, setup, body)                                                                    \
    static u32 name(u32 rounds, u32 arg) {                                                         \
        u32 start, end;                                                                            \
        __asm__ volatile(".set push\n.set noreorder\n" setup                                       \
                         "\nlw %[s], 0(%[t])\nnop\n"                                               \
                         "1:\n.rept 16\n" body "\n.endr\n"                                         \
                         "addiu %[n], %[n], -1\nbnez %[n], 1b\nnop\n"                              \
                         "lw %[e], 0(%[t])\nnop\n.set pop\n"                                       \
                         : [s] "=&r"(start), [e] "=&r"(end), [n] "+r"(rounds), [a] "+r"(arg)      \
                         : [t] "r"(counter)                                                        \
                         : "$8", "$9", "$10", "$11", "$31", "hi", "lo", "memory");                 \
        return end - start;                                                                        \
    }

// The loop alone, and the pipeline.
TEST(t_nop, "", "nop")
TEST(t_addu_chain, "li $8, 1\nli $9, 1", "addu $8, $8, $9")
TEST(t_addu_four, "li $8, 1\nli $9, 1\nli $10, 1\nli $11, 1",
     "addu $8, $8, $0\naddu $9, $9, $0\naddu $10, $10, $0\naddu $11, $11, $0")
// The multiplier and divider: MFLO waits for them.
TEST(t_mult_mflo, "li $8, 3\nli $9, 5", "mult $8, $9\nmflo $10")
TEST(t_multu_mflo, "li $8, 3\nli $9, 5", "multu $8, $9\nmflo $10")
TEST(t_mult_big_mflo, "li $8, 0x12345678\nli $9, 0x7654321", "mult $8, $9\nmflo $10")
TEST(t_mult_apart, "li $8, 3\nli $9, 5", "mult $8, $9\nnop\nnop\nnop\nnop\nnop\nnop\nnop\nnop\nmflo $10")
TEST(t_div_mflo, "li $8, 12345\nli $9, 7", "div $0, $8, $9\nmflo $10")
TEST(t_divu_mflo, "li $8, 12345\nli $9, 7", "divu $0, $8, $9\nmflo $10")
TEST(t_mult_mult, "li $8, 3\nli $9, 5", "mult $8, $9")
// Branches and calls.
TEST(t_taken, "", "b 2f\nnop\n2:")
TEST(t_not_taken, "", "bne $0, $0, 2f\nnop\n2:")
TEST(t_call, "", "jal leaf\nnop")
// COP0 reads.
TEST(t_mfc0_status, "", "mfc0 $8, $12\nnop")

// Loads: a chain of pointers from %[a], each waiting for the one before; loads of one address
// that don't depend on each other; a load with its result used after the delay slot.
TEST(t_load_chain, "", "lw %[a], 0(%[a])\nnop")
TEST(t_load_same, "", "lw $8, 0(%[a])")
TEST(t_load_byte, "", "lbu $8, 0(%[a])")
TEST(t_load_half, "", "lhu $8, 0(%[a])")
TEST(t_load_use, "li $9, 1", "lw $8, 0(%[a])\nnop\naddu $9, $8, $0")
TEST(t_load_alu, "li $9, 1", "lw $8, 0(%[a])\naddu $9, $9, $0\naddu $9, $9, $0\naddu $9, $9, $0")
// Stores: 16 words a round, the same 64 bytes each round; then a store and a load after it.
TEST(t_store_run, "",
     "sw $0, 0(%[a])\nsw $0, 4(%[a])\nsw $0, 8(%[a])\nsw $0, 12(%[a])\nsw $0, 16(%[a])\n"
     "sw $0, 20(%[a])\nsw $0, 24(%[a])\nsw $0, 28(%[a])\nsw $0, 32(%[a])\nsw $0, 36(%[a])\n"
     "sw $0, 40(%[a])\nsw $0, 44(%[a])\nsw $0, 48(%[a])\nsw $0, 52(%[a])\nsw $0, 56(%[a])\n"
     "sw $0, 60(%[a])")
TEST(t_store_alu, "li $9, 1", "sw $0, 0(%[a])\naddu $9, $9, $0\naddu $9, $9, $0\naddu $9, $9, $0")
TEST(t_store_load, "", "sw $0, 0(%[a])\nlw $8, 4(%[a])\nnop")
TEST(t_store_byte, "", "sb $0, 0(%[a])")

// Second round. The multiplier and divider with %[a] as one operand and 3 or 7 as the other,
// for where their times change with the operands.
TEST(t_mult_rs, "li $9, 3", "mult %[a], $9\nmflo $10")
TEST(t_mult_rt, "li $9, 3", "mult $9, %[a]\nmflo $10")
TEST(t_multu_rs, "li $9, 3", "multu %[a], $9\nmflo $10")
TEST(t_div_rs, "li $9, 7", "div $0, %[a], $9\nmflo $10")
TEST(t_div_rt, "li $9, 0x7fffffff", "div $0, $9, %[a]\nmflo $10")
// Whether a slow load stalls at once, or only when its result is used: three independent
// instructions after it, then the same with the third using it.
TEST(t_load_then_alu, "li $9, 1\nli $10, 1\nli $11, 1",
     "lw $8, 0(%[a])\naddu $9, $9, $0\naddu $10, $10, $0\naddu $11, $11, $0")
TEST(t_load_then_use, "li $9, 1\nli $10, 1\nli $11, 1",
     "lw $8, 0(%[a])\naddu $9, $9, $0\naddu $10, $10, $0\naddu $11, $8, $0")
// Two stores in a row, then ALU work: whether stores queue.
TEST(t_store_pair_alu, "li $9, 1",
     "sw $0, 0(%[a])\nsw $0, 4(%[a])\naddu $9, $9, $0\naddu $9, $9, $0\naddu $9, $9, $0\n"
     "addu $9, $9, $0")

// Fourth round: a data cache miss, each load a line on from the last, followed by work that
// doesn't use it, that does, and by another load.
TEST(t_miss_then_alu, "li $10, 1\nli $11, 1",
     "lw $8, 0(%[a])\naddiu %[a], %[a], 16\naddu $10, $10, $0\naddu $11, $11, $0")
TEST(t_miss_then_use, "li $10, 1\nli $11, 1",
     "lw $8, 0(%[a])\naddiu %[a], %[a], 16\naddu $10, $10, $0\naddu $11, $8, $0")
TEST(t_miss_then_load, "",
     "lw $8, 0(%[a])\nlw $9, 4(%[a])\naddiu %[a], %[a], 16\nnop")

// Fifth round: calls through a register, to a function in the ROM that returns at once, for what
// the ROM's code costs to fetch.
TEST(t_call_register, "", "jalr %[a]\nnop")

// Straight-line code, called whole: 1,024 instructions fill the 4 KB instruction cache, 4,096
// don't, so each call of the long one misses all the way through. The short one is called through
// KSEG1 too, which fetches without the cache.
__asm__(".set push\n.set noreorder\n.text\n.align 4\n"
        "leaf:\njr $31\nnop\n"
        ".align 4\nshort_run:\n.rept 510\nnop\n.endr\njr $31\nnop\n"
        ".align 4\nlong_run:\n.rept 4094\nnop\n.endr\njr $31\nnop\n"
        ".align 4\nrun_768:\n.rept 766\nnop\n.endr\njr $31\nnop\n"
        ".align 4\nrun_1024:\n.rept 1022\nnop\n.endr\njr $31\nnop\n"
        ".align 4\nrun_1280:\n.rept 1278\nnop\n.endr\njr $31\nnop\n"
        ".align 4\nrun_2048:\n.rept 2046\nnop\n.endr\njr $31\nnop\n"
        ".align 4\nrun_2560:\n.rept 2558\nnop\n.endr\njr $31\nnop\n"
        ".align 4\nrun_3072:\n.rept 3070\nnop\n.endr\njr $31\nnop\n"
        ".align 4\nrun_3584:\n.rept 3582\nnop\n.endr\njr $31\nnop\n.set pop\n");
void short_run(void);
void leaf(void);
static void* leaf_address(void) {
    return (void*)leaf;
}
void long_run(void);
void run_768(void);
void run_1024(void);
void run_1280(void);
void run_2048(void);
void run_2560(void);
void run_3072(void);
void run_3584(void);

static u32 code_run(void (*function)(void)) {
    const u32 start = *counter;
    function();
    const u32 end = *counter;
    return end - start;
}

#define CHAIN_WORDS 4096
static u32 chain[CHAIN_WORDS] __attribute__((aligned(16)));

// Links `count` words `stride` bytes apart, from `base`, into a ring, each holding the next one's
// address seen through `alias`. Returns the first's.
static u32 link(u32* base, u32 count, u32 stride, u32 alias) {
    for (u32 i = 0; i < count; ++i) {
        const u32 next = (i + 1) % count;
        *(u32*)((u8*)base + i * stride) = ((u32)base + next * stride) | alias;
    }
    return (u32)base | alias;
}

typedef u32 (*Test)(u32, u32);

static void run(const char* name, Test test, int body, u32 rounds, u32 arg) {
    best = 0xFFFFFFFF;
    for (int i = 0; i < REPEATS; ++i) {
        int state;
        CpuSuspendIntr(&state);
        const u32 cycles = test(rounds, arg);
        CpuResumeIntr(state);
        if (cycles < best) {
            best = cycles;
        }
    }
    report(name, body, rounds);
}

// The scratchpad's tests, with what was there kept and put back, and interrupts off throughout so
// that nothing else on the IOP sees it changed.
static u32 scratchpad_kept[256];

static void run_on_scratchpad(void) {
    int state;
    CpuSuspendIntr(&state);
    volatile u32* const words = (volatile u32*)SCRATCHPAD;
    for (int i = 0; i < 256; ++i) {
        scratchpad_kept[i] = words[i];
    }
    u32 results[3];
    const char* names[3] = {"load-chain-scratchpad", "load-same-scratchpad",
                            "store-run-scratchpad"};
    const int bodies[3] = {2, 1, 16};
    const u32 rounds = 64;
    const u32 first = link((u32*)SCRATCHPAD, 256, 4, 0);
    for (int test = 0; test < 3; ++test) {
        results[test] = 0xFFFFFFFF;
        for (int i = 0; i < REPEATS; ++i) {
            const u32 cycles = test == 0   ? t_load_chain(rounds, first)
                               : test == 1 ? t_load_same(rounds, SCRATCHPAD)
                                           : t_store_run(rounds, SCRATCHPAD);
            results[test] = cycles < results[test] ? cycles : results[test];
        }
    }
    for (int i = 0; i < 256; ++i) {
        words[i] = scratchpad_kept[i];
    }
    CpuResumeIntr(state);
    for (int test = 0; test < 3; ++test) {
        best = results[test];
        report(names[test], bodies[test], rounds);
    }
}

static void run_code(const char* name, void (*function)(void), int instructions) {
    best = 0xFFFFFFFF;
    for (int i = 0; i < REPEATS; ++i) {
        int state;
        CpuSuspendIntr(&state);
        const u32 cycles = code_run(function);
        CpuResumeIntr(state);
        if (cycles < best) {
            best = cycles;
        }
    }
    printf("iop_timing: %s %u %u\n", name, (unsigned)instructions, (unsigned)best);
}

// The timer manager's counter for the IOP's clock, at 32 bits and no prescale, found among the
// six timers' count registers as the one that moves between two of its own reads.
static int find_counter(void) {
    static const u32 counts[] = {0xBF801100, 0xBF801110, 0xBF801120,
                                 0xBF801480, 0xBF801490, 0xBF8014A0};
    const int timer = AllocHardTimer(SYSCLOCK, 32, 1);
    if (timer < 0) {
        printf("iop_timing: no timer (%d)\n", timer);
        return 0;
    }
    SetTimerMode(timer, 0); // Free-running, from the IOP's clock, no interrupts
    for (u32 i = 0; i < sizeof(counts) / sizeof(counts[0]); ++i) {
        volatile u32* candidate = (volatile u32*)counts[i];
        const u32 before = GetTimerCounter(timer);
        const u32 seen = *candidate;
        const u32 after = GetTimerCounter(timer);
        if (before <= seen && seen <= after && after - before < 1000) {
            counter = candidate;
            printf("iop_timing: counting with the timer at %08x\n", (unsigned)counts[i]);
            return 1;
        }
    }
    printf("iop_timing: the timer's count register wasn't found\n");
    return 0;
}

int _start(int argc, char* argv[]) {
    (void)argc;
    (void)argv;
    printf("iop_timing: starting\n");
    if (!find_counter()) {
        printf("iop_timing finished: FAILED\n");
        return MODULE_NO_RESIDENT_END;
    }
    const u32 rounds = 64; // 1,024 of each instruction

    run("nop", t_nop, 1, rounds, 0);
    run("addu-chain", t_addu_chain, 1, rounds, 0);
    run("addu-four", t_addu_four, 4, rounds, 0);
    run("mult-mflo", t_mult_mflo, 2, rounds, 0);
    run("multu-mflo", t_multu_mflo, 2, rounds, 0);
    run("mult-big-mflo", t_mult_big_mflo, 2, rounds, 0);
    run("mult-apart", t_mult_apart, 10, rounds, 0);
    run("div-mflo", t_div_mflo, 2, rounds, 0);
    run("divu-mflo", t_divu_mflo, 2, rounds, 0);
    run("mult-mult", t_mult_mult, 1, rounds, 0);
    run("taken", t_taken, 2, rounds, 0);
    run("not-taken", t_not_taken, 2, rounds, 0);
    run("call", t_call, 4, rounds, 0); // jal, its slot, jr, its slot
    run("mfc0-status", t_mfc0_status, 2, rounds, 0);

    // Main memory, through KSEG0 as the module's own data is, through KSEG1, and the scratchpad.
    run("load-chain", t_load_chain, 2, rounds, link(chain, CHAIN_WORDS, 4, 0));
    run("load-chain-uncached", t_load_chain, 2, rounds, link(chain, CHAIN_WORDS, 4, UNCACHED));
    run("load-same", t_load_same, 1, rounds, (u32)chain);
    run("load-same-uncached", t_load_same, 1, rounds, (u32)chain | UNCACHED);
    run("load-byte", t_load_byte, 1, rounds, (u32)chain);
    run("load-half", t_load_half, 1, rounds, (u32)chain);
    run("load-use", t_load_use, 3, rounds, (u32)chain);
    run("load-alu", t_load_alu, 4, rounds, (u32)chain);
    run("store-run", t_store_run, 16, rounds, (u32)chain);
    run("store-run-uncached", t_store_run, 16, rounds, (u32)chain | UNCACHED);
    run_on_scratchpad();
    run("store-alu", t_store_alu, 4, rounds, (u32)chain);
    run("store-load", t_store_load, 3, rounds, (u32)chain);
    run("store-byte", t_store_byte, 1, rounds, (u32)chain);

    // Registers, read only: the INTC's mask, the DMAC's priorities, a timer's count, the SIF's
    // SMFLG, SIO2's control, the drive's N status, and the SPU2's first core's attributes.
    run("read-intc", t_load_same, 1, rounds, 0xBF801074);
    run("read-dpcr", t_load_same, 1, rounds, 0xBF8010F0);
    run("read-timer", t_load_same, 1, rounds, (u32)counter);
    run("read-sif", t_load_same, 1, rounds, 0xBD000030);
    run("read-sio2", t_load_same, 1, rounds, 0xBF808268);
    run("read-cdvd", t_load_byte, 1, rounds, 0xBF402005);
    run("read-spu2", t_load_half, 1, rounds, 0xBF90019A);

    // Code: a run that fits the instruction cache, one that doesn't, and the first without it.
    run_code("code-short", short_run, 512);
    run_code("code-long", long_run, 4096);
    run_code("code-short-uncached", (void (*)(void))((u32)short_run | UNCACHED), 512);

    // Second round. Loads through KSEG0 round rings of one word every 4 bytes, of growing size,
    // for whether they're cached and how much; then rings of 256 words at growing strides, for
    // how long a line is.
    static const u32 ring_words[] = {16, 64, 256, 512, 1024, 2048, 4096};
    for (u32 i = 0; i < sizeof(ring_words) / sizeof(ring_words[0]); ++i) {
        char name[32];
        sprintf(name, "ring-%u", (unsigned)(ring_words[i] * 4));
        run(name, t_load_chain, 2, rounds, link(chain, ring_words[i], 4, 0));
    }
    static const u32 strides[] = {8, 16, 32, 64};
    for (u32 i = 0; i < sizeof(strides) / sizeof(strides[0]); ++i) {
        char name[32];
        sprintf(name, "stride-%u", (unsigned)strides[i]);
        run(name, t_load_chain, 2, rounds, link(chain, CHAIN_WORDS * 4 / strides[i], strides[i], 0));
    }
    // A slow load followed by work that doesn't use it, and by work that does.
    run("uncached-then-alu", t_load_then_alu, 4, rounds, (u32)chain | UNCACHED);
    run("uncached-then-use", t_load_then_use, 4, rounds, (u32)chain | UNCACHED);
    run("intc-then-alu", t_load_then_alu, 4, rounds, 0xBF801074);
    run("intc-then-use", t_load_then_use, 4, rounds, 0xBF801074);
    run("store-pair-alu", t_store_pair_alu, 6, rounds, (u32)chain);

    // The multiplier and divider by operand.
    static const u32 operands[] = {0, 1, 0x7FF, 0x800, 0xFFFFF, 0x100000,
                                   0x7FFFFFFF, 0xFFFFFFFF, 0xFFFFF800, 0xFFFFF7FF, 0x80000000};
    for (u32 i = 0; i < sizeof(operands) / sizeof(operands[0]); ++i) {
        char name[40];
        sprintf(name, "mult-rs-%08x", (unsigned)operands[i]);
        run(name, t_mult_rs, 2, rounds, operands[i]);
        sprintf(name, "mult-rt-%08x", (unsigned)operands[i]);
        run(name, t_mult_rt, 2, rounds, operands[i]);
        sprintf(name, "div-rs-%08x", (unsigned)operands[i]);
        run(name, t_div_rs, 2, rounds, operands[i]);
        if (operands[i] != 0) {
            sprintf(name, "div-rt-%08x", (unsigned)operands[i]);
            run(name, t_div_rt, 2, rounds, operands[i]);
        }
    }

    // The instruction cache's size: runs of 768 to 2,048 instructions.
    run_code("code-768", run_768, 768);
    run_code("code-1024", run_1024, 1024);
    run_code("code-1280", run_1280, 1280);
    run_code("code-2048", run_2048, 2048);

    // Third round: the instruction cache's size between 8 and 16 KB, and MULTU's thresholds.
    run_code("code-2560", run_2560, 2560);
    run_code("code-3072", run_3072, 3072);
    run_code("code-3584", run_3584, 3584);
    static const u32 unsigned_operands[] = {0x7FF, 0x800, 0xFFFFF, 0x100000, 0xFFFFFFFF,
                                            0xFFFFF800};
    for (u32 i = 0; i < sizeof(unsigned_operands) / sizeof(unsigned_operands[0]); ++i) {
        char name[40];
        sprintf(name, "multu-rs-%08x", (unsigned)unsigned_operands[i]);
        run(name, t_multu_rs, 2, rounds, unsigned_operands[i]);
    }

    // Fourth round: misses with work after them; the BIOS ROM read through KSEG1 and KSEG0; main
    // memory through KSEG0's own addresses.
    const u32 lines = (CHAIN_WORDS * 4) / (16 * 16); // Rounds that walk the buffer once
    run("miss-then-alu", t_miss_then_alu, 4, lines, (u32)chain);
    run("miss-then-use", t_miss_then_use, 4, lines, (u32)chain);
    run("miss-then-load", t_miss_then_load, 4, lines, (u32)chain);
    run("read-rom", t_load_same, 1, rounds, 0xBFC00000);
    run("read-rom-kseg0", t_load_same, 1, rounds, 0x9FC00000);
    run("read-rom-chain", t_load_then_use, 4, rounds, 0xBFC00100);
    run("load-chain-kseg0", t_load_chain, 2, rounds, link(chain, CHAIN_WORDS, 4, 0x80000000));
    run("load-same-kseg0", t_load_same, 1, rounds, (u32)chain | 0x80000000);

    // Fifth round: the ROM's code, through a stub found in it that only returns.
    u32 stub = 0;
    for (u32 at = 0xBFC00000; at < 0xBFC10000 && stub == 0; at += 4) {
        if (*(volatile u32*)at == 0x03E00008 && *(volatile u32*)(at + 4) == 0) {
            stub = at;
        }
    }
    if (stub != 0) {
        printf("iop_timing: a stub in the ROM at %08x\n", (unsigned)stub);
        run("call-ram", t_call_register, 4, rounds, (u32)leaf_address());
        run("call-rom-kseg1", t_call_register, 4, rounds, stub);
        run("call-rom-kseg0", t_call_register, 4, rounds, stub - 0x20000000);
        run("call-ram-kseg1", t_call_register, 4, rounds, (u32)leaf_address() | UNCACHED);
    }

    printf("iop_timing finished: ok\n");
    return MODULE_NO_RESIDENT_END;
}
