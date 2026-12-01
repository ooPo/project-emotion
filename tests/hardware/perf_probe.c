// The EE's performance counters on a real PS2: which bits of PCCR can be written, which
// register numbers reach it and the two counters, and what each event counts over a fixed
// loop. Loaded through ps2link, it prints its answers a line each, "perf: <what> <value>", for
// scripts/fpu-probe --set counters to compare with the emulator's.
//
// A counter that reaches its top bit raises an exception while counting is on, so every count
// here starts from 0 and runs a few thousand cycles, and the top bit is only ever written
// with counting off.

#include <kernel.h>
#include <stdio.h>
#include <tamtypes.h>

#define CTE 0x80000000u
#define MODES0 (0xFu << 1)  // EXL0, K0, S0, U0
#define MODES1 (0xFu << 11) // The same for counter 1

// By their encodings, with the value in $8, as the assembler takes only counters 0 and 1:
// MFPC and MTPC have the low bit set and the number above it, MFPS and MTPS the same without.
#define ACCESSORS(n)                                                                               \
    __attribute__((unused)) static u32 mfpc_##n(void) {                                            \
        register u32 value asm("$8") = 0;                                                          \
        asm volatile(".word 0x4008C801 | (" #n " << 1)" : "=r"(value));                            \
        return value;                                                                              \
    }                                                                                              \
    __attribute__((unused)) static void mtpc_##n(u32 given) {                                      \
        register u32 value asm("$8") = given;                                                      \
        asm volatile(".word 0x4088C801 | (" #n " << 1)\nsync.p" : : "r"(value));                   \
    }                                                                                              \
    __attribute__((unused)) static u32 mfps_##n(void) {                                            \
        register u32 value asm("$8") = 0;                                                          \
        asm volatile(".word 0x4008C800 | (" #n " << 1)" : "=r"(value));                            \
        return value;                                                                              \
    }                                                                                              \
    __attribute__((unused)) static void mtps_##n(u32 given) {                                      \
        register u32 value asm("$8") = given;                                                      \
        asm volatile(".word 0x4088C800 | (" #n " << 1)\nsync.p" : : "r"(value));                   \
    }
ACCESSORS(0)
ACCESSORS(1)
ACCESSORS(2)
ACCESSORS(3)
ACCESSORS(4)
ACCESSORS(5)
ACCESSORS(30)
ACCESSORS(31)

// Counts with PCCR as given over 256 rounds of three NOPs, from 0, and stops.
static void count(u32 pccr, u32* first, u32* second) {
    mtps_0(0);
    mtpc_0(0);
    mtpc_1(0);
    mtps_0(pccr);
    for (u32 i = 0; i < 0x100; i++) {
        asm volatile("nop\nnop\nnop\n");
    }
    mtps_0(0);
    *first = mfpc_0();
    *second = mfpc_1();
}

int main(void) {
    printf("perf_probe: starting\n");
    mtps_0(0);

    mtpc_0(0x89ABCDEF);
    mtpc_1(0x01234567);
    printf("perf: counter-0-written 89abcdef %08x\n", (unsigned)mfpc_0());
    printf("perf: counter-1-written 01234567 %08x\n", (unsigned)mfpc_1());
    mtpc_0(0);
    mtpc_1(0);

    static const u32 written[] = {0x7FFFFFFF, 0x000FFBFE, 0x7FF00401, 0x00000001,
                                  0x00000400, 0x7FF00000, 0x000003E0, 0x000F8000};
    for (u32 i = 0; i < sizeof(written) / sizeof(written[0]); ++i) {
        mtps_0(written[i]);
        printf("perf: pccr-written %08x %08x\n", (unsigned)written[i], (unsigned)mfps_0());
    }
    mtps_0(0);
    mtps_0(CTE); // Counting on, with no mode chosen for either counter
    printf("perf: pccr-written 80000000 %08x\n", (unsigned)mfps_0());
    mtps_0(0);

    // Which numbers reach which counter, reading and writing.
    mtpc_0(1);
    mtpc_1(2);
    printf("perf: counters-read-as-0-to-5-30-31 %u%u%u%u%u%u%u%u\n", (unsigned)mfpc_0(),
           (unsigned)mfpc_1(), (unsigned)mfpc_2(), (unsigned)mfpc_3(), (unsigned)mfpc_4(),
           (unsigned)mfpc_5(), (unsigned)mfpc_30(), (unsigned)mfpc_31());
    mtpc_30(4);
    mtpc_31(5);
    printf("perf: after-writing-30-and-31 %u%u\n", (unsigned)mfpc_0(), (unsigned)mfpc_1());
    mtpc_2(6);
    mtpc_3(7);
    printf("perf: after-writing-2-and-3 %u%u\n", (unsigned)mfpc_0(), (unsigned)mfpc_1());
    mtpc_0(0);
    mtpc_1(0);

    // PCCR by other numbers.
    mtps_0(0x00008020);
    printf("perf: pccr-read-as-1-2-3-30-31 %08x-%08x-%08x-%08x-%08x\n", (unsigned)mfps_1(),
           (unsigned)mfps_2(), (unsigned)mfps_3(), (unsigned)mfps_30(), (unsigned)mfps_31());
    mtps_0(0);
    mtps_1(0x00000020);
    printf("perf: pccr-after-writing-1 %08x\n", (unsigned)mfps_0());
    mtps_2(0x00000040);
    printf("perf: pccr-after-writing-2 %08x\n", (unsigned)mfps_0());
    mtps_30(0x00000060);
    printf("perf: pccr-after-writing-30 %08x\n", (unsigned)mfps_0());
    mtps_31(0x00000080);
    printf("perf: pccr-after-writing-31 %08x\n", (unsigned)mfps_0());
    mtps_0(0);

    // Each event on each counter, in every mode, three times over.
    for (u32 event = 0; event < 32; ++event) {
        for (u32 round = 0; round < 3; ++round) {
            u32 first, second, other;
            count(CTE | MODES0 | (event << 5), &first, &other);
            count(CTE | MODES1 | (event << 15), &other, &second);
            printf("perf: event-%u round-%u-counter-0 %u\n", (unsigned)event, (unsigned)round,
                   (unsigned)first);
            printf("perf: event-%u round-%u-counter-1 %u\n", (unsigned)event, (unsigned)round,
                   (unsigned)second);
        }
    }

    // Cycles, by which mode bits are set, and with counting off.
    static const char* const modes[] = {"exl", "kernel", "supervisor", "user"};
    for (u32 mode = 0; mode < 4; ++mode) {
        u32 first, second;
        count(CTE | (2u << mode) | (1u << 5) | (0x800u << mode) | (1u << 15), &first, &second);
        printf("perf: cycles-in-mode %s-counts-0 %s\n", modes[mode], first != 0 ? "yes" : "no");
        printf("perf: cycles-in-mode %s-counts-1 %s\n", modes[mode], second != 0 ? "yes" : "no");
    }
    u32 first, second;
    count(MODES0 | (1u << 5) | MODES1 | (1u << 15), &first, &second);
    printf("perf: cycles-with-counting-off %u-%u\n", (unsigned)first, (unsigned)second);
    count(CTE | (1u << 5) | (1u << 15), &first, &second);
    printf("perf: cycles-with-no-mode %u-%u\n", (unsigned)first, (unsigned)second);

    printf("perf_probe finished: ok\n");
    SleepThread();
    return 0;
}
