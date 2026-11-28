// The EE FPU's DIV.S, SQRT.S and RSQRT.S on a real PS2, over operands a script chooses, to set
// beside the VU divider's results for the same ones (docs/hardware/vu-hardware.md, "The
// divider"). Loaded through ps2link, it reads host:fpu.in, a count and then for each case three
// words (0 for DIV, 1 for SQRT, 2 for RSQRT; a; b), and writes host:fpu.out, a word for each:
// a / b, the root of b, or a over the root of b.

#include <kernel.h>
#include <malloc.h>
#include <stdio.h>
#include <string.h>
#include <tamtypes.h>

static u32 div_s(u32 a, u32 b) {
    u32 r;
    __asm__ volatile("mtc1 %1, $f0\n\tmtc1 %2, $f1\n\tdiv.s $f2, $f0, $f1\n\tmfc1 %0, $f2"
                     : "=r"(r) : "r"(a), "r"(b) : "$f0", "$f1", "$f2");
    return r;
}

static u32 sqrt_s(u32 b) {
    u32 r;
    __asm__ volatile("mtc1 %1, $f1\n\tsqrt.s $f2, $f1\n\tmfc1 %0, $f2"
                     : "=r"(r) : "r"(b) : "$f1", "$f2");
    return r;
}

static u32 rsqrt_s(u32 a, u32 b) {
    u32 r;
    __asm__ volatile("mtc1 %1, $f0\n\tmtc1 %2, $f1\n\trsqrt.s $f2, $f0, $f1\n\tmfc1 %0, $f2"
                     : "=r"(r) : "r"(a), "r"(b) : "$f0", "$f1", "$f2");
    return r;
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
        results[i] = cases[i * 3] == 0 ? div_s(a, b) : cases[i * 3] == 1 ? sqrt_s(b) : rsqrt_s(a, b);
    }
    FILE* out = fopen("host:fpu.out", "wb");
    fwrite(results, 4, count, out);
    fclose(out);
    printf("fpu_div_probe finished: %s, %u cases\n", got == count ? "ok" : "FAILED",
           (unsigned)count);
    SleepThread();
    return 0;
}
