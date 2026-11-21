// The EE FPU's ADD.S and SUB.S on a real PS2, over pairs of operands whose exponents differ by 0
// to 26, where how the smaller is aligned, and whether a guard bit is kept, shows in the result's
// last bit. Loaded through ps2link; scripts/fpu-probe runs it on the console and in the emulator
// and compares. It prints each result as
//   fpu: <add|sub> <a> <b> <result>
// all as the floats' bits in hex. The operands come from a fixed generator, so both runs see the
// same ones.

#include <kernel.h>
#include <stdio.h>
#include <tamtypes.h>

static u32 state = 0x2545F491u;

static u32 next(void) {
    state = state * 1664525u + 1013904223u;
    return state;
}

static u32 add_s(u32 a, u32 b) {
    u32 r;
    __asm__ volatile("mtc1 %1, $f0\n\tmtc1 %2, $f1\n\tadd.s $f2, $f0, $f1\n\tmfc1 %0, $f2"
                     : "=r"(r) : "r"(a), "r"(b) : "$f0", "$f1", "$f2");
    return r;
}

static u32 sub_s(u32 a, u32 b) {
    u32 r;
    __asm__ volatile("mtc1 %1, $f0\n\tmtc1 %2, $f1\n\tsub.s $f2, $f0, $f1\n\tmfc1 %0, $f2"
                     : "=r"(r) : "r"(a), "r"(b) : "$f0", "$f1", "$f2");
    return r;
}

int main(void) {
    printf("fpu: starting\n");
    for (u32 i = 0; i < 540; ++i) {
        const u32 distance = i % 27;
        const u32 exponent = 100 + next() % 50;
        const u32 a = (next() & 0x80000000u) | exponent << 23 | (next() & 0x7FFFFF);
        const u32 b = (next() & 0x80000000u) | (exponent - distance) << 23 | (next() & 0x7FFFFF);
        printf("fpu: add %08x %08x %08x\n", (unsigned)a, (unsigned)b, (unsigned)add_s(a, b));
        printf("fpu: sub %08x %08x %08x\n", (unsigned)a, (unsigned)b, (unsigned)sub_s(a, b));
    }
    printf("fpu_probe finished: ok\n");
    SleepThread();
    return 0;
}
