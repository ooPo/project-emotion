// The EE FPU's arithmetic on a real PS2, over operands a script chooses: first DIV.S, SQRT.S
// and RSQRT.S, to set beside the VU divider's results for the same ones
// (docs/hardware/vu-hardware.md, "The divider"), and since 2026-12-02 MUL.S, ADD.S, SUB.S and
// the accumulator's instructions. Loaded through ps2link, it reads host:fpu.in, a count and
// then for each case three words (what to do; a; b), and writes host:fpu.out, a word for each:
//   0 a / b    1 the root of b    2 a over the root of b    3 a * b    4 a + b    5 a - b
//   6 MULA.S: ACC = a * b, and 0    7 ADDA.S: ACC = a + b, and 0
//   8 MADD.S: ACC + a * b           9 MSUB.S: ACC - a * b
//   10 MADDA.S: ACC += a * b, and 0    11 MSUBA.S: ACC -= a * b, and 0
//   12 the control register FCR31, as it stands    13 FCR31 = a, and 0
// The accumulator and the flags stay as the last case left them, so a script sets the
// accumulator with 6 or 7, clears the flags with 13, and reads them with 12 after the case
// it's asking about.

#include <kernel.h>
#include <malloc.h>
#include <stdio.h>
#include <string.h>
#include <tamtypes.h>

static u32 div_s(u32 a, u32 b) {
    u32 r;
    __asm__ volatile("mtc1 %1, $f0\n\tmtc1 %2, $f1\n\tdiv.s $f2, $f0, $f1\n\tmfc1 %0, $f2"
                     : "=r"(r)
                     : "r"(a), "r"(b)
                     : "$f0", "$f1", "$f2");
    return r;
}

static u32 sqrt_s(u32 b) {
    u32 r;
    __asm__ volatile("mtc1 %1, $f1\n\tsqrt.s $f2, $f1\n\tmfc1 %0, $f2"
                     : "=r"(r)
                     : "r"(b)
                     : "$f1", "$f2");
    return r;
}

static u32 rsqrt_s(u32 a, u32 b) {
    u32 r;
    __asm__ volatile("mtc1 %1, $f0\n\tmtc1 %2, $f1\n\trsqrt.s $f2, $f0, $f1\n\tmfc1 %0, $f2"
                     : "=r"(r)
                     : "r"(a), "r"(b)
                     : "$f0", "$f1", "$f2");
    return r;
}

#define TWO_IN_ONE_OUT(name, instruction)                                                          \
    static u32 name(u32 a, u32 b) {                                                                \
        u32 r;                                                                                     \
        __asm__ volatile("mtc1 %1, $f0\n\tmtc1 %2, $f1\n\t" instruction                            \
                         " $f2, $f0, $f1\n\tmfc1 %0, $f2"                                          \
                         : "=r"(r)                                                                 \
                         : "r"(a), "r"(b)                                                          \
                         : "$f0", "$f1", "$f2");                                                   \
        return r;                                                                                  \
    }
#define TWO_IN_TO_ACC(name, instruction)                                                           \
    static u32 name(u32 a, u32 b) {                                                                \
        __asm__ volatile("mtc1 %0, $f0\n\tmtc1 %1, $f1\n\t" instruction " $f0, $f1"                \
                         :                                                                         \
                         : "r"(a), "r"(b)                                                          \
                         : "$f0", "$f1");                                                          \
        return 0;                                                                                  \
    }
TWO_IN_ONE_OUT(mul_s, "mul.s")
TWO_IN_ONE_OUT(add_s, "add.s")
TWO_IN_ONE_OUT(sub_s, "sub.s")
TWO_IN_ONE_OUT(madd_s, "madd.s")
TWO_IN_ONE_OUT(msub_s, "msub.s")
TWO_IN_TO_ACC(mula_s, "mula.s")
TWO_IN_TO_ACC(adda_s, "adda.s")
TWO_IN_TO_ACC(madda_s, "madda.s")
TWO_IN_TO_ACC(msuba_s, "msuba.s")

static u32 answer(u32 what, u32 a, u32 b) {
    switch (what) {
    case 0: return div_s(a, b);
    case 1: return sqrt_s(b);
    case 2: return rsqrt_s(a, b);
    case 3: return mul_s(a, b);
    case 4: return add_s(a, b);
    case 5: return sub_s(a, b);
    case 6: return mula_s(a, b);
    case 7: return adda_s(a, b);
    case 8: return madd_s(a, b);
    case 9: return msub_s(a, b);
    case 10: return madda_s(a, b);
    case 11: return msuba_s(a, b);
    case 12: {
        u32 r;
        __asm__ volatile("cfc1 %0, $31" : "=r"(r));
        return r;
    }
    default: __asm__ volatile("ctc1 %0, $31" : : "r"(a)); return 0;
    }
}

int main(void) {
    printf("fpu_div_probe: starting\n");
    FILE* in = fopen("host:fpu.in", "rb");
    if (in == NULL) {
        printf("fpu_div_probe finished: FAILED, no host:fpu.in\n");
        SleepThread();
    }
    u32 count = 0;
    fread(&count, 4, 1, in);
    u32* cases = memalign(64, count * 12);
    u32* results = memalign(64, count * 4);
    const size_t got = fread(cases, 12, count, in);
    fclose(in);
    for (u32 i = 0; i < count; ++i) {
        const u32 a = cases[i * 3 + 1];
        const u32 b = cases[i * 3 + 2];
        results[i] = answer(cases[i * 3], a, b);
    }
    FILE* out = fopen("host:fpu.out", "wb");
    fwrite(results, 4, count, out);
    fclose(out);
    printf("fpu_div_probe finished: %s, %u cases\n", got == count ? "ok" : "FAILED",
           (unsigned)count);
    SleepThread();
    return 0;
}
