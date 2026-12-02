// VU0's control registers 16 to 31 as the EE reaches them, with CFC2 and CTC2, on a real PS2:
// which bits each keeps. Loaded through ps2link, it prints its answers a line each,
// "ccr: <what> <value>", for scripts/fpu-probe --set vu0-control to compare with the
// emulator's.
//
// Register 26, TPC, is left out but for whether writes move it: resetting or breaking VU0
// leaves it at a value that differs from run to run. Register 28, FBRST, resets and stops the VUs,
// and 31, CMSAR1, starts VU1 wherever it's told. So VU1's program memory is filled first with pairs
// that end at once, and both VUs are reset at the end.

#include <kernel.h>
#include <stdio.h>
#include <tamtypes.h>

#define VU1_CODE ((volatile u32*)0x11008000)
#define VU1_CODE_WORDS 4096
#define VU1_DATA ((volatile u32*)0x1100C000)

// By their encodings, with the value in $8: the register's number is a field of each.
#define ACCESSORS(n)                                                                               \
    static u32 cfc2_##n(void) {                                                                    \
        register u32 value asm("$8") = 0;                                                          \
        asm volatile(".word 0x48480000 | (" #n " << 11)" : "=r"(value));                           \
        return value;                                                                              \
    }                                                                                              \
    static void ctc2_##n(u32 given) {                                                              \
        register u32 value asm("$8") = given;                                                      \
        asm volatile(".word 0x48C80000 | (" #n " << 11)" : : "r"(value));                          \
    }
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

// All ones written and the register read straight after, with a VNOP between, as
// ps2autotests' cpu/vu0_macro/transfer does it.
#define AT_ONCE(n)                                                                                 \
    static u32 at_once_##n(void) {                                                                 \
        register u32 value asm("$8") = 0xFFFFFFFF;                                                 \
        asm volatile(".word 0x48C80000 | (" #n " << 11)\nvnop\n.word 0x48480000 | (" #n " << 11)"  \
                     : "+r"(value));                                                               \
        return value;                                                                              \
    }
AT_ONCE(24)
AT_ONCE(28)

// How long a reset through FBRST takes to clear the enable bits: the register written, a count
// of NOPs, and the read, from an 8-byte boundary.
#define AFTER(n)                                                                                   \
    static u32 after_##n(u32 given) {                                                              \
        register u32 value asm("$8") = given;                                                      \
        asm volatile(".set push\n.set noreorder\n.align 3\n.word 0x48C8E000\n.rept " #n            \
                     "\nnop\n.endr\n.word 0x4848E000\n.set pop"                                    \
                     : "+r"(value));                                                               \
        return value;                                                                              \
    }
AFTER(0)
AFTER(1)
AFTER(2)
AFTER(3)
AFTER(4)
AFTER(5)
AFTER(6)
AFTER(7)
AFTER(8)
AFTER(9)
AFTER(10)
AFTER(11)
AFTER(12)
AFTER(14)
AFTER(16)
AFTER(20)
AFTER(24)
AFTER(32)
AFTER(48)
AFTER(64)
// And from a word past a boundary, as the EE issues its instructions in pairs.
#define AFTER_ODD(n)                                                                               \
    static u32 after_odd_##n(u32 given) {                                                          \
        register u32 value asm("$8") = given;                                                      \
        asm volatile(".set push\n.set noreorder\n.align 3\nnop\n.word 0x48C8E000\n.rept " #n       \
                     "\nnop\n.endr\n.word 0x4848E000\n.set pop"                                    \
                     : "+r"(value));                                                               \
        return value;                                                                              \
    }
AFTER_ODD(2)
AFTER_ODD(3)
AFTER_ODD(4)
AFTER_ODD(5)
AFTER_ODD(6)
AFTER_ODD(7)
static u32 (*const delayed_odd[])(u32) = {after_odd_2, after_odd_3, after_odd_4,
                                          after_odd_5, after_odd_6, after_odd_7};

// The same with a division and a read of its quotient, which takes 37 cycles, in place of
// the NOPs: whether the delay is a count of instructions or of cycles.
static u32 after_division(u32 given) {
    register u32 value asm("$8") = given;
    asm volatile(".set push\n.set noreorder\n.align 3\n.word 0x48C8E000\ndiv $0, $8, $8\n"
                 "mflo $9\n.word 0x4848E000\n.set pop"
                 : "+r"(value)
                 :
                 : "$9", "hi", "lo");
    return value;
}

// With a VU0 instruction (VNOP, 0x4A0002FF) in place of the NOPs: ps2autotests' console reads
// the enables cleared two instructions after the write when one stands between.
static u32 after_vnop(u32 given) {
    register u32 value asm("$8") = given;
    asm volatile(".set push\n.set noreorder\n.align 3\n.word 0x48C8E000\n.word 0x4A0002FF\n"
                 ".word 0x4848E000\n.set pop"
                 : "+r"(value));
    return value;
}
// A VNOP before the write and none after.
static u32 after_vnop_before(u32 given) {
    register u32 value asm("$8") = given;
    asm volatile(".set push\n.set noreorder\n.align 3\n.word 0x4A0002FF\n.word 0x48C8E000\n"
                 ".word 0x4848E000\n.set pop"
                 : "+r"(value));
    return value;
}
// A NOP, then a VNOP, then the read; and a VNOP, then a NOP.
static u32 after_nop_vnop(u32 given) {
    register u32 value asm("$8") = given;
    asm volatile(".set push\n.set noreorder\n.align 3\n.word 0x48C8E000\nnop\n.word 0x4A0002FF\n"
                 ".word 0x4848E000\n.set pop"
                 : "+r"(value));
    return value;
}
static u32 after_vnop_nop(u32 given) {
    register u32 value asm("$8") = given;
    asm volatile(".set push\n.set noreorder\n.align 3\n.word 0x48C8E000\n.word 0x4A0002FF\nnop\n"
                 ".word 0x4848E000\n.set pop"
                 : "+r"(value));
    return value;
}
// As ps2autotests has it: VNOP, the write of all ones, VNOP, the read.
static u32 as_autotests(void) {
    register u32 value asm("$8") = 0xFFFFFFFF;
    asm volatile(".set push\n.set noreorder\n.word 0x4A0002FF\n.word 0x48C8E000\n.word 0x4A0002FF\n"
                 ".word 0x4848E000\nsync\n.set pop"
                 : "+r"(value));
    return value;
}

typedef u32 (*Delayed)(u32);
static const Delayed delayed[] = {after_0,  after_1,  after_2,  after_3,  after_4,
                                  after_5,  after_6,  after_7,  after_8,  after_9,
                                  after_10, after_11, after_12, after_14, after_16,
                                  after_20, after_24, after_32, after_48, after_64};
static const u32 delays[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 14, 16, 20, 24, 32, 48, 64};

typedef u32 (*Reader)(void);
typedef void (*Writer)(u32);
static const Reader readers[16] = {cfc2_16, cfc2_17, cfc2_18, cfc2_19, cfc2_20, cfc2_21,
                                   cfc2_22, cfc2_23, cfc2_24, cfc2_25, cfc2_26, cfc2_27,
                                   cfc2_28, cfc2_29, cfc2_30, cfc2_31};
static const Writer writers[16] = {ctc2_16, ctc2_17, ctc2_18, ctc2_19, ctc2_20, ctc2_21,
                                   ctc2_22, ctc2_23, ctc2_24, ctc2_25, ctc2_26, ctc2_27,
                                   ctc2_28, ctc2_29, ctc2_30, ctc2_31};

static void settle(void) {
    for (u32 i = 0; i < 20000; ++i) {
        asm volatile("nop");
    }
}

static void all(const char* when) {
    for (u32 reg = 16; reg < 32; ++reg) {
        if (reg != 26 && reg != 30) {
            printf("ccr: all-%s %u %08x\n", when, (unsigned)reg, (unsigned)readers[reg - 16]());
        }
    }
    printf("ccr: all-%s 26-is-30 %s\n", when, cfc2_26() == cfc2_30() ? "yes" : "no");
}

int main(void) {
    printf("vu0_control_probe: starting\n");
    for (u32 i = 0; i < VU1_CODE_WORDS; i += 2) {
        VU1_CODE[i] = 0x8000033C;     // Lower: NOP
        VU1_CODE[i + 1] = 0x400002FF; // Upper: NOP, with the E bit
    }
    ctc2_28(0x202); // Reset both VUs
    settle();
    ctc2_28(0);
    all("at-first");

    static const u32 values[] = {0xFFFFFFFF, 0x00000000, 0x12345678, 0xA5A5A5A5, 0x00000000};
    // All but FBRST and CMSAR1, each written and read back.
    for (u32 reg = 16; reg < 32; ++reg) {
        if (reg == 28 || reg == 31) {
            continue;
        }
        if (reg == 26 || reg == 30) {
            // TPC, which a reset or a forced break through FBRST leaves somewhere new each
            // run: only whether a write moves it.
            const u32 before = readers[reg - 16]();
            writers[reg - 16](0xFFFFFFFF);
            const u32 after_ones = readers[reg - 16]();
            writers[reg - 16](0);
            printf("ccr: written-%u moves-it %s\n", (unsigned)reg,
                   before == after_ones && before == readers[reg - 16]() ? "no" : "yes");
            continue;
        }
        for (u32 i = 0; i < sizeof(values) / sizeof(values[0]); ++i) {
            writers[reg - 16](values[i]);
            printf("ccr: written-%u %08x-%u %08x\n", (unsigned)reg, (unsigned)values[i],
                   (unsigned)i, (unsigned)readers[reg - 16]());
        }
    }
    all("after-those");

    // FBRST: its enable bits alone, then everything, which resets.
    ctc2_28(0xC0C);
    printf("ccr: written-28 00000c0c %08x\n", (unsigned)cfc2_28());
    all("with-fbrst-c0c");
    ctc2_28(0);
    printf("ccr: written-28 00000000 %08x\n", (unsigned)cfc2_28());
    ctc2_28(0xFFFFFFFF);
    settle();
    printf("ccr: written-28 ffffffff %08x\n", (unsigned)cfc2_28());
    ctc2_28(0);
    printf("ccr: written-28 00000000-again %08x\n", (unsigned)cfc2_28());

    // CMSAR1 starts VU1, which ends at once whatever the address.
    static const u32 starts[] = {0x0000, 0x0010, 0xFFFF, 0xFFFFFFFF};
    for (u32 i = 0; i < sizeof(starts) / sizeof(starts[0]); ++i) {
        ctc2_31(starts[i]);
        settle();
        printf("ccr: written-31 %08x-reads %08x\n", (unsigned)starts[i], (unsigned)cfc2_31());
        printf("ccr: written-31 %08x-vpu-stat %08x\n", (unsigned)starts[i], (unsigned)cfc2_29());
    }
    all("at-last");

    // FBRST written with everything, a reset among it, and read at once: by 24, by 28, and
    // each again, then after a wait.
    ctc2_28(0x202);
    settle();
    ctc2_28(0);
    printf("ccr: at-once 24-first %08x\n", (unsigned)at_once_24());
    printf("ccr: at-once 28-after-it %08x\n", (unsigned)at_once_28());
    printf("ccr: at-once 24-again %08x\n", (unsigned)at_once_24());
    printf("ccr: at-once 28-again %08x\n", (unsigned)at_once_28());
    settle();
    printf("ccr: at-once then-after-a-wait %08x\n", (unsigned)cfc2_28());
    ctc2_28(0x202);
    settle();
    ctc2_28(0);
    printf("ccr: at-once 28-first %08x\n", (unsigned)at_once_28());
    printf("ccr: at-once 24-after-it %08x\n", (unsigned)at_once_24());
    ctc2_28(0x202);
    settle();
    ctc2_28(0);

    // The enables written with a reset of both VUs, of VU0 alone and of VU1 alone, and read a
    // count of NOPs later.
    static const u32 resets[] = {0xE0E, 0xC0E, 0xE0C};
    for (u32 which = 0; which < sizeof(resets) / sizeof(resets[0]); ++which) {
        for (u32 i = 0; i < sizeof(delays) / sizeof(delays[0]); ++i) {
            ctc2_28(0x202);
            settle();
            ctc2_28(0);
            printf("ccr: reset-%03x after-%u-nops %08x\n", (unsigned)resets[which],
                   (unsigned)delays[i], (unsigned)delayed[i](resets[which]));
        }
        for (u32 i = 0; i < 6; ++i) {
            ctc2_28(0x202);
            settle();
            ctc2_28(0);
            printf("ccr: reset-%03x after-%u-nops-off-a-boundary %08x\n", (unsigned)resets[which],
                   (unsigned)(i + 2), (unsigned)delayed_odd[i](resets[which]));
        }
        ctc2_28(0x202);
        settle();
        ctc2_28(0);
        printf("ccr: reset-%03x after-a-division %08x\n", (unsigned)resets[which],
               (unsigned)after_division(resets[which]));
        settle();
        printf("ccr: reset-%03x after-a-wait %08x\n", (unsigned)resets[which], (unsigned)cfc2_28());
    }
    static const Delayed with_vnop[] = {after_vnop, after_vnop_before, after_nop_vnop,
                                        after_vnop_nop};
    static const char* const vnop_names[] = {"after-a-vnop", "after-a-vnop-before-it",
                                             "after-a-nop-and-a-vnop", "after-a-vnop-and-a-nop"};
    for (u32 i = 0; i < 4; ++i) {
        ctc2_28(0x202);
        settle();
        ctc2_28(0);
        printf("ccr: reset-e0e %s %08x\n", vnop_names[i], (unsigned)with_vnop[i](0xE0E));
    }
    ctc2_28(0x202);
    settle();
    ctc2_28(0);
    printf("ccr: reset-all as-autotests %08x\n", (unsigned)as_autotests());
    ctc2_28(0x202);
    settle();
    ctc2_28(0);

    // Registers 27 and 31 read the same. Does a write to 27 start VU1 as one to 31 does? A
    // program at 0 that stores 0x55 in VU1's memory says.
    VU1_CODE[0] = (0x08u << 25) | (1 << 16) | 0x55; // IADDIU VI1, VI0, 0x55
    VU1_CODE[1] = 0x000002FF;
    VU1_CODE[2] = (0x05u << 25) | (8 << 21) | (1 << 16); // ISW.x VI1, 0(VI0)
    VU1_CODE[3] = 0x400002FF;
    VU1_CODE[5] = 0x000002FF;
    ctc2_28(0x202);
    settle();
    ctc2_28(0);
    for (u32 reg = 27; reg <= 31; reg += 4) {
        VU1_DATA[0] = 0;
        writers[reg - 16](0);
        settle();
        printf("ccr: written-%u starts-vu1 %s\n", (unsigned)reg,
               VU1_DATA[0] == 0x55 ? "yes" : "no");
    }

    ctc2_28(0x202);
    settle();
    ctc2_28(0);
    printf("vu0_control_probe finished: ok\n");
    SleepThread();
    return 0;
}
