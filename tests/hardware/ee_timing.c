// Times the EE's own work on a real PS2 with Count: its pipeline, its caches and its memory.
// Loaded through ps2link; scripts/ee-timing runs it on the console and in the emulator and
// compares what each prints.
//
// Each test is a loop whose body is one instruction, or a short group, written 16 times, so the
// loop's own three instructions (addiu, bnez and its delay slot) are a small share. A test runs
// 8 times and keeps its fastest, so that interrupts drop out. Each line printed is
//   ee_timing: <test> <instructions timed, the loop's own left out> <fastest cycles>
// and scripts/ee-timing works out cycles per instruction.
//
// The program runs in user mode, where the kernel maps main memory cached at its physical
// address, uncached at 0x20000000 above it, uncached-accelerated at 0x30000000, the scratchpad at
// 0x70000000 and the registers at their physical addresses.

#include <kernel.h>
#include <stdio.h>
#include <tamtypes.h>

#define REPEATS 8
#define UNCACHED 0x20000000
#define ACCELERATED 0x30000000
#define SCRATCHPAD 0x70000000

static u32 best;

static void report(const char* name, int body, u32 rounds) {
    printf("ee_timing: %s %u %u\n", name, (unsigned)(body * 16 * rounds), (unsigned)best);
}

// A loop of `rounds` rounds of `body` written 16 times, with `setup` before Count is read.
// %[a] is a register holding `arg` that a body may use; $8 to $11 and $f0 to $f3 are free.
#define TEST(name, setup, body)                                                                    \
    static u32 name(u32 rounds, u32 arg) {                                                         \
        u32 start, end;                                                                            \
        __asm__ volatile(".set push\n.set noreorder\n" setup                                       \
                         "\nsync.l\nmfc0 %[s], $9\nsync.p\n"                                       \
                         "1:\n.rept 16\n" body "\n.endr\n"                                         \
                         "addiu %[n], %[n], -1\nbnez %[n], 1b\nnop\n"                              \
                         "mfc0 %[e], $9\nsync.p\n.set pop\n"                                       \
                         : [s] "=&r"(start), [e] "=&r"(end), [n] "+r"(rounds), [a] "+r"(arg)      \
                         :                                                                         \
                         : "$8", "$9", "$10", "$11", "$31", "$f0", "$f1", "$f2", "$f3", "hi",     \
                           "lo", "memory");                                                        \
        return end - start;                                                                        \
    }

// The loop alone, and the pipeline.
TEST(t_nop, "", "nop")
TEST(t_addu_chain, "li $8, 1\nli $9, 1", "addu $8, $8, $9")
TEST(t_addu_pairs, "li $8, 1\nli $9, 1\nli $10, 1\nli $11, 1", "addu $8, $8, $9\naddu $10, $10, $11")
TEST(t_mult_chain, "li $8, 3\nli $9, 1", "mult $8, $8, $9")
TEST(t_div_chain, "li $8, 12345\nli $9, 1", "div $0, $8, $9\nmflo $8")
TEST(t_mfc0_count, "", "mfc0 $8, $9")
TEST(t_sync, "", "sync")
TEST(t_sync_p, "", "sync.p")
TEST(t_sync_l, "", "sync.l")

// The FPU, with $f0 and $f1 both 1.0.
#define ONES "lui $8, 0x3f80\nmtc1 $8, $f0\nmtc1 $8, $f1\nmtc1 $8, $f2"
TEST(t_add_s_chain, ONES, "add.s $f0, $f0, $f1")
TEST(t_mul_s_chain, ONES, "mul.s $f0, $f0, $f1")
TEST(t_madda_s_chain, ONES "\nmula.s $f1, $f1", "madda.s $f1, $f2")
TEST(t_div_s_chain, ONES, "div.s $f0, $f0, $f1")
TEST(t_sqrt_s_chain, ONES, "sqrt.s $f0, $f0")
TEST(t_rsqrt_s_chain, ONES, "rsqrt.s $f0, $f0, $f1")

// Loads: each follows a chain of pointers from %[a], so each waits for the one before.
TEST(t_load_chain, "", "lw %[a], 0(%[a])")
// Loads that don't depend on each other, from one address.
TEST(t_load_same, "", "lw $8, 0(%[a])")
// Stores: 16 words a round, the same 64 bytes each round.
TEST(t_store_run, "",
     "sw $0, 0(%[a])\nsw $0, 4(%[a])\nsw $0, 8(%[a])\nsw $0, 12(%[a])\nsw $0, 16(%[a])\n"
     "sw $0, 20(%[a])\nsw $0, 24(%[a])\nsw $0, 28(%[a])\nsw $0, 32(%[a])\nsw $0, 36(%[a])\n"
     "sw $0, 40(%[a])\nsw $0, 44(%[a])\nsw $0, 48(%[a])\nsw $0, 52(%[a])\nsw $0, 56(%[a])\n"
     "sw $0, 60(%[a])")
TEST(t_store_quad, "", "sq $0, 0(%[a])")
// Stores a line apart: one to each line, in order.
TEST(t_store_lines, "", "sw $0, 0(%[a])\naddiu %[a], %[a], 64")
// Calls to a function that returns at once.
TEST(t_call, "", "jal leaf\nnop")

// Straight-line code, called whole: 2,048 instructions fit the 16 KB instruction cache, 8,192
// don't, so each call of the long one misses all the way through.
__asm__(".set push\n.set noreorder\n.text\n.align 6\n"
        "leaf:\njr $31\nnop\n"
        "short_run:\n.rept 2046\nnop\n.endr\njr $31\nnop\n"
        "long_run:\n.rept 8190\nnop\n.endr\njr $31\nnop\n.set pop\n");
void short_run(void);
void long_run(void);

static u32 code_run(void (*function)(void)) {
    u32 start, end;
    __asm__ volatile("sync.l\nmfc0 %0, $9\nsync.p" : "=r"(start));
    function();
    __asm__ volatile("mfc0 %0, $9\nsync.p" : "=r"(end));
    return end - start;
}

#define CHAIN_BYTES (1 << 20)
static u32 chain[CHAIN_BYTES / 4] __attribute__((aligned(64)));
static u32 near_chain[16] __attribute__((aligned(64)));

// Links `count` words `stride` bytes apart, from `base`, into a ring, each holding the next one's
// address seen through `alias`. Returns the first's.
static u32 link(u32* base, u32 count, u32 stride, u32 alias) {
    for (u32 i = 0; i < count; ++i) {
        const u32 next = (i + 1) % count;
        *(u32*)((u8*)base + i * stride) = ((u32)base + next * stride) | alias;
    }
    FlushCache(0); // Write back, so uncached reads see it, and start cold
    return (u32)base | alias;
}

typedef u32 (*Test)(u32, u32);

static void run(const char* name, Test test, int body, u32 rounds, u32 arg) {
    best = 0xFFFFFFFF;
    for (int i = 0; i < REPEATS; ++i) {
        const u32 cycles = test(rounds, arg);
        if (cycles < best) {
            best = cycles;
        }
    }
    report(name, body, rounds);
}

// Stores to `lines` lines a line apart from `base`, untimed: they allocate lines in the data
// cache, dirty, if a store miss allocates.
static void store_lines(u32 base, u32 lines) {
    t_store_lines(lines / 16, base);
}

// Store misses: stores to cold lines in order; then whether those stores left their lines in the
// cache, by a chase through them; then what a load miss costs when it evicts a dirty line.
static void run_store_misses(void) {
    best = 0xFFFFFFFF;
    for (int i = 0; i < REPEATS; ++i) {
        FlushCache(0);
        const u32 cycles = t_store_lines(256, (u32)chain);
        best = cycles < best ? cycles : best;
    }
    report("store-miss-lines", 2, 256); // A store and an ADDIU each

    // 64 lines (4 KB): the chain's pointers at the start of each line, the stores beside them.
    const u32 first = link(chain, 64, 64, 0);
    best = 0xFFFFFFFF;
    for (int i = 0; i < REPEATS; ++i) {
        FlushCache(0);
        const u32 cycles = t_load_chain(4, first);
        best = cycles < best ? cycles : best;
    }
    report("load-cold-64", 1, 4);
    best = 0xFFFFFFFF;
    for (int i = 0; i < REPEATS; ++i) {
        FlushCache(0);
        store_lines((u32)chain + 4, 64);
        const u32 cycles = t_load_chain(4, first);
        best = cycles < best ? cycles : best;
    }
    report("store-then-load", 1, 4);

    // 128 lines (8 KB, the whole cache) dirtied, then a chase through 128 others 64 KB away,
    // which fall in the same sets.
    u32* const other = chain + 65536 / 4;
    const u32 far = link(other, 128, 64, 0);
    best = 0xFFFFFFFF;
    for (int i = 0; i < REPEATS; ++i) {
        FlushCache(0);
        const u32 cycles = t_load_chain(8, far);
        best = cycles < best ? cycles : best;
    }
    report("load-cold-128", 1, 8);
    best = 0xFFFFFFFF;
    for (int i = 0; i < REPEATS; ++i) {
        FlushCache(0);
        store_lines((u32)chain + 4, 128);
        const u32 cycles = t_load_chain(8, far);
        best = cycles < best ? cycles : best;
    }
    report("load-evicting-dirty", 1, 8);
}

// A chain is read cold each time: its cache is flushed between runs.
static void run_cold(const char* name, u32 rounds, u32 first) {
    best = 0xFFFFFFFF;
    for (int i = 0; i < REPEATS; ++i) {
        FlushCache(0);
        const u32 cycles = t_load_chain(rounds, first);
        if (cycles < best) {
            best = cycles;
        }
    }
    report(name, 1, rounds);
}

int main(void) {
    printf("ee_timing: starting\n");
    const u32 rounds = 256; // 4,096 of each instruction

    run("nop", t_nop, 1, rounds, 0);
    run("addu-chain", t_addu_chain, 1, rounds, 0);
    run("addu-pairs", t_addu_pairs, 2, rounds, 0);
    run("mult-chain", t_mult_chain, 1, rounds, 0);
    run("div-mflo-chain", t_div_chain, 2, rounds, 0);
    run("mfc0-count", t_mfc0_count, 1, rounds, 0);
    run("sync", t_sync, 1, rounds, 0);
    run("sync.p", t_sync_p, 1, rounds, 0);
    run("sync.l", t_sync_l, 1, rounds, 0);
    run("add.s-chain", t_add_s_chain, 1, rounds, 0);
    run("mul.s-chain", t_mul_s_chain, 1, rounds, 0);
    run("madda.s-chain", t_madda_s_chain, 1, rounds, 0);
    run("div.s-chain", t_div_s_chain, 1, rounds, 0);
    run("sqrt.s-chain", t_sqrt_s_chain, 1, rounds, 0);
    run("rsqrt.s-chain", t_rsqrt_s_chain, 1, rounds, 0);
    run("call", t_call, 4, rounds, 0); // jal, its slot, jr, its slot

    // Loads that hit the data cache: a ring of 16 words in one line.
    run("load-hit-chain", t_load_chain, 1, rounds, link(near_chain, 16, 4, 0));
    run("load-hit-same", t_load_same, 1, rounds, (u32)near_chain);
    // Loads that miss: 4,096 lines one after another (256 KB, past the 8 KB cache), then lines
    // 65 apart (4,160 bytes), which leaves RDRAM's open page each time.
    run_cold("load-miss-lines", rounds, link(chain, 4096, 64, 0));
    run_cold("load-miss-scattered", rounds, link(chain, 252, 4160, 0));
    // Uncached: words one after another, and lines apart; then uncached-accelerated, and the
    // scratchpad.
    run_cold("load-uncached-words", rounds, link(chain, 4096, 4, UNCACHED));
    run_cold("load-uncached-lines", rounds, link(chain, 4096, 64, UNCACHED));
    run_cold("load-accelerated-words", rounds, link(chain, 4096, 4, ACCELERATED));
    run_cold("load-scratchpad", rounds, link((u32*)SCRATCHPAD, 4096, 4, 0));

    // Stores, cached and uncached, and quadwords to the scratchpad.
    run("store-cached", t_store_run, 16, rounds, (u32)chain);
    run("store-uncached", t_store_run, 16, rounds, (u32)chain | UNCACHED);
    run("store-accelerated", t_store_run, 16, rounds, (u32)chain | ACCELERATED);
    run("store-scratchpad", t_store_run, 16, rounds, SCRATCHPAD);
    run("store-quad-uncached", t_store_quad, 1, rounds, (u32)chain | UNCACHED);

    run_store_misses();

    // Reads of registers: INTC's I_STAT, timer 0's count, the DMAC's D_STAT, SIF's SMFLG,
    // GIF_STAT and the GS's CSR.
    run("read-i-stat", t_load_same, 1, rounds, 0x1000F000);
    run("read-t0-count", t_load_same, 1, rounds, 0x10000000);
    run("read-d-stat", t_load_same, 1, rounds, 0x1000E010);
    run("read-smflg", t_load_same, 1, rounds, 0x1000F230);
    run("read-gif-stat", t_load_same, 1, rounds, 0x10003020);
    run("read-gs-csr", t_load_same, 1, rounds, 0x12001000);

    // Code: the short one called twice and the second timed, as the long one empties the
    // cache; the long one misses all the way through.
    u32 fastest_short = 0xFFFFFFFF, fastest_long = 0xFFFFFFFF;
    for (int i = 0; i < REPEATS; ++i) {
        code_run(short_run); // Fills the cache, which the long run emptied
        const u32 a = code_run(short_run);
        const u32 b = code_run(long_run);
        fastest_short = a < fastest_short ? a : fastest_short;
        fastest_long = b < fastest_long ? b : fastest_long;
    }
    printf("ee_timing: code-2048 2048 %u\n", (unsigned)fastest_short);
    printf("ee_timing: code-8192 8192 %u\n", (unsigned)fastest_long);

    printf("ee_timing finished: ok\n");
    SleepThread();
    return 0;
}
