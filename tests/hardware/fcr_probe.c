// The FPU's control registers as CFC1 and CTC1 reach them on a real PS2: what each of the 32
// register numbers reads, and which numbers a write to FCR31 can be made through. Loaded
// through ps2link, it prints its answers a line each, "fcr: <what> <value>", for
// scripts/fpu-probe --set control to compare with the emulator's.

#include <kernel.h>
#include <stdio.h>
#include <tamtypes.h>

// By their encodings, with the value in $8: the register's number is a field of each.
#define ACCESSORS(n)                                                                               \
    static u32 cfc1_##n(void) {                                                                    \
        register u32 value asm("$8") = 0;                                                          \
        asm volatile(".word 0x44480000 | (" #n " << 11)\nnop" : "=r"(value));                      \
        return value;                                                                              \
    }                                                                                              \
    static void ctc1_##n(u32 given) {                                                              \
        register u32 value asm("$8") = given;                                                      \
        asm volatile(".word 0x44C80000 | (" #n " << 11)\nnop" : : "r"(value));                     \
    }
ACCESSORS(0)
ACCESSORS(1)
ACCESSORS(2)
ACCESSORS(3)
ACCESSORS(4)
ACCESSORS(5)
ACCESSORS(6)
ACCESSORS(7)
ACCESSORS(8)
ACCESSORS(9)
ACCESSORS(10)
ACCESSORS(11)
ACCESSORS(12)
ACCESSORS(13)
ACCESSORS(14)
ACCESSORS(15)
ACCESSORS(16)
ACCESSORS(17)
ACCESSORS(18)
ACCESSORS(19)
ACCESSORS(20)
ACCESSORS(21)
ACCESSORS(22)
ACCESSORS(23)
ACCESSORS(24)
ACCESSORS(25)
ACCESSORS(26)
ACCESSORS(27)
ACCESSORS(28)
ACCESSORS(29)
ACCESSORS(30)
ACCESSORS(31)

typedef u32 (*Reader)(void);
typedef void (*Writer)(u32);
static const Reader readers[32] = {cfc1_0,  cfc1_1,  cfc1_2,  cfc1_3,  cfc1_4,  cfc1_5,  cfc1_6,
                                   cfc1_7,  cfc1_8,  cfc1_9,  cfc1_10, cfc1_11, cfc1_12, cfc1_13,
                                   cfc1_14, cfc1_15, cfc1_16, cfc1_17, cfc1_18, cfc1_19, cfc1_20,
                                   cfc1_21, cfc1_22, cfc1_23, cfc1_24, cfc1_25, cfc1_26, cfc1_27,
                                   cfc1_28, cfc1_29, cfc1_30, cfc1_31};
static const Writer writers[32] = {ctc1_0,  ctc1_1,  ctc1_2,  ctc1_3,  ctc1_4,  ctc1_5,  ctc1_6,
                                   ctc1_7,  ctc1_8,  ctc1_9,  ctc1_10, ctc1_11, ctc1_12, ctc1_13,
                                   ctc1_14, ctc1_15, ctc1_16, ctc1_17, ctc1_18, ctc1_19, ctc1_20,
                                   ctc1_21, ctc1_22, ctc1_23, ctc1_24, ctc1_25, ctc1_26, ctc1_27,
                                   ctc1_28, ctc1_29, ctc1_30, ctc1_31};

static void all(const char* when) {
    for (u32 reg = 0; reg < 32; ++reg) {
        printf("fcr: all-%s %u %08x\n", when, (unsigned)reg, (unsigned)readers[reg]());
    }
}

int main(void) {
    printf("fcr_probe: starting\n");
    ctc1_31(0);
    all("cleared");
    ctc1_31(0xFFFFFFFF);
    all("set");

    // Each number written with everything from a cleared FCR31, then with nothing from a
    // full one: what the number itself, 0 and 31 read after each.
    for (u32 reg = 0; reg < 32; ++reg) {
        ctc1_31(0);
        writers[reg](0xFFFFFFFF);
        printf("fcr: ones-by-%u itself %08x\n", (unsigned)reg, (unsigned)readers[reg]());
        printf("fcr: ones-by-%u fcr0 %08x\n", (unsigned)reg, (unsigned)cfc1_0());
        printf("fcr: ones-by-%u fcr31 %08x\n", (unsigned)reg, (unsigned)cfc1_31());
        ctc1_31(0xFFFFFFFF);
        writers[reg](0);
        printf("fcr: zero-by-%u itself %08x\n", (unsigned)reg, (unsigned)readers[reg]());
        printf("fcr: zero-by-%u fcr0 %08x\n", (unsigned)reg, (unsigned)cfc1_0());
        printf("fcr: zero-by-%u fcr31 %08x\n", (unsigned)reg, (unsigned)cfc1_31());
    }

    // FCR31 a bit at a time.
    for (u32 bit = 0; bit < 32; ++bit) {
        ctc1_31(1u << bit);
        printf("fcr: bit %u %08x\n", (unsigned)bit, (unsigned)cfc1_31());
    }
    ctc1_31(0);
    printf("fcr_probe finished: ok\n");
    SleepThread();
    return 0;
}
